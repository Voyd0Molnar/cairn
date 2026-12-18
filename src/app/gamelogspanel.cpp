// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "gamelogspanel.h"

#include "service.h"
#include "sizes.h"
#include "theme.h"

#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QDate>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QSyntaxHighlighter>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

using namespace slc;

namespace {

constexpr qint64 kTail = 8 * 1024 * 1024; // what is shown at first of a big log

// Errors red, warnings amber, Wine's "fixme" grey: the lines worth reading stand out.
class LogHighlighter : public QSyntaxHighlighter {
public:
    using QSyntaxHighlighter::QSyntaxHighlighter;

protected:
    void highlightBlock(const QString &text) override
    {
        QTextCharFormat f;
        switch (lineLevel(text.toUtf8())) {
        case LineLevel::Error:
            f.setForeground(QColor(0xe5, 0x48, 0x4d));
            f.setFontWeight(QFont::DemiBold);
            break;
        case LineLevel::Warning:
            f.setForeground(QColor(0xd9, 0x8e, 0x1c));
            break;
        case LineLevel::Fixme:
            f.setForeground(QColor(0x88, 0x88, 0x88));
            break;
        case LineLevel::Plain:
            return;
        }
        setFormat(0, int(text.size()), f);
    }
};

QString kindTitle(LogFile::Kind k)
{
    switch (k) {
    case LogFile::Proton:
        return QCoreApplication::translate("GameLogsPanel", "Proton");
    case LogFile::Graphics:
        return QCoreApplication::translate("GameLogsPanel", "DXVK and VKD3D");
    case LogFile::Steam:
        return QCoreApplication::translate("GameLogsPanel", "Steam");
    case LogFile::Service:
        return QCoreApplication::translate("GameLogsPanel", "CAIRN's services");
    }
    return {};
}

QString esc(const QString &s) { return s.toHtmlEscaped(); }

} // namespace

QString GameLogsPanel::helpText()
{
    return tr("Proton writes a log only when asked: put <code>PROTON_LOG=1 %command%</code> in a game's "
              "Launch Options in Steam, or switch it on for every game here.");
}

GameLogsPanel::GameLogsPanel(QWidget *parent) : QWidget(parent)
{
    // How to get Proton logs at all (they are off unless asked for) is in the page's help.
    auto *copy = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-copy")), tr("Copy launch option"));
    connect(copy, &QPushButton::clicked, this, [this] {
        QGuiApplication::clipboard()->setText(QStringLiteral("PROTON_LOG=1 %command%"));
        emit status(tr("Copied. Paste it into the game's Launch Options in Steam (Properties → General)."));
    });
    m_everyGame = new SwitchButton;
    m_everyGame->setChecked(service::protonLogsForEveryGame());
    m_everyGame->setToolTip(tr("Sets PROTON_LOG=1 for your whole login session (%1); the logs go to %2. Takes effect after "
                               "you log in again. A log can grow to hundreds of MB, so switch it off once you have what you "
                               "need.").arg(service::protonLogEnvFile(), protonLogFolder()));
    auto *everyLabel = new QLabel(tr("Every game"));
    auto *top = new QHBoxLayout;
    top->addWidget(copy);
    top->addStretch();
    top->addWidget(everyLabel);
    top->addWidget(m_everyGame);
    connect(m_everyGame, &SwitchButton::toggled, this, [this](bool on) {
        QString err;
        if (!service::setProtonLogsForEveryGame(on, &err)) {
            QMessageBox::warning(this, tr("Proton logs"), err);
            const QSignalBlocker b(m_everyGame);
            m_everyGame->setChecked(!on);
            return;
        }
        emit status(on ? tr("Proton will write a log for every game you start after you log in again.")
                       : tr("Proton logs for every game are off after you log in again."));
        updateSessionNote();
    });
    // The setting is a session variable: some desktop sessions never hand it to Steam.
    m_sessionNote = new QLabel;
    m_sessionNote->setWordWrap(true);
    m_sessionNote->setText(tr("This desktop session did not get PROTON_LOG=1, so games started now write no Proton log. "
                              "Sessions that take their environment from systemd (KDE Plasma, GNOME, uwsm) pass it after "
                              "you log in again; others (labwc, Wayfire, Niri, Hyprland on its own) never do. A game's own "
                              "launch options work in every session: Library → Play → Launch options → Write a Proton log."));
    updateSessionNote();

    // Left: the logs, by kind.
    m_onlyLabel = new QLabel;
    m_onlyLabel->setWordWrap(true);
    m_onlyLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // a long game name wraps, never widens the page
    m_showAll = new QPushButton(tr("Show all logs"));
    auto *onlyBar = new QHBoxLayout;
    onlyBar->addWidget(m_onlyLabel, 1);
    auto *refresh = new QPushButton(QIcon::fromTheme(QStringLiteral("view-refresh")), tr("Look again"));
    onlyBar->addWidget(refresh);
    m_list = new QTreeWidget;
    m_list->setHeaderLabels({tr("Log"), tr("Changed"), tr("Size")});
    m_list->setRootIsDecorated(true);
    m_list->setUniformRowHeights(true);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    auto *left = new QWidget;
    left->setMinimumWidth(300); // room for the log names beside the date and size
    auto *ll = new QVBoxLayout(left);
    ll->setContentsMargins(0, 0, 0, 0);
    ll->addLayout(onlyBar);
    // Under the count, not beside it: the list stays narrow in every language.
    auto *allRow = new QHBoxLayout;
    allRow->addWidget(m_showAll);
    allRow->addStretch();
    ll->addLayout(allRow);
    ll->addWidget(m_list, 1);

    // Right: what it says.
    m_title = new QLabel;
    Theme::heading(m_title, 2);
    m_title->setWordWrap(true); // a long file name must not widen the window
    m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_summary = new QLabel;
    m_summary->setWordWrap(true);
    m_summary->setTextFormat(Qt::RichText);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_summary->setObjectName(QStringLiteral("logSummary"));
    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Find in the log"));
    m_search->setClearButtonEnabled(true);
    m_level = new QComboBox;
    m_level->addItem(tr("All lines"), 0);
    m_level->addItem(tr("Warnings and errors"), 1);
    m_level->addItem(tr("Errors only"), 2);
    m_level->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_level->setMinimumContentsLength(10);
    m_whole = new QPushButton(tr("Show the whole log"));
    m_folder = new QPushButton(QIcon::fromTheme(QStringLiteral("document-open-folder")), tr("Open folder"));
    m_trash = new QPushButton(QIcon::fromTheme(QStringLiteral("user-trash")), tr("Move to trash"));
    // Two rows, so the pane stays narrow in every language: what to show, then the file itself.
    auto *find = new QHBoxLayout;
    find->addWidget(m_search, 1);
    find->addWidget(m_level);
    find->addWidget(m_whole);
    auto *tools = new QHBoxLayout;
    tools->addWidget(m_folder);
    tools->addWidget(m_trash);
    tools->addStretch();
    m_view = new QPlainTextEdit;
    m_view->setReadOnly(true);
    m_view->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_view->setFont(Theme::monoFont());
    m_view->setMaximumBlockCount(0);
    new LogHighlighter(m_view->document());
    auto *right = new QWidget;
    auto *rl = new QVBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->addWidget(m_title);
    rl->addWidget(m_summary);
    rl->addLayout(find);
    rl->addLayout(tools);
    rl->addWidget(m_view, 1);

    auto *split = new QSplitter;
    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 2);
    split->setSizes({420, 900});
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(12, 10, 12, 10);
    lay->addLayout(top);
    lay->addWidget(m_sessionNote);
    lay->addWidget(split, 1);

    connect(m_showAll, &QPushButton::clicked, this, [this] { showApp(0); });
    connect(refresh, &QPushButton::clicked, this, &GameLogsPanel::reload);
    connect(&m_finder, &QFutureWatcher<QList<LogFile>>::finished, this, [this] {
        m_logs = m_finder.result();
        fillList();
    });
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *it) {
        if (it && it->data(0, Qt::UserRole).isValid())
            open(it->data(0, Qt::UserRole).toInt());
    });
    connect(m_search, &QLineEdit::textChanged, this, &GameLogsPanel::showText);
    connect(m_level, &QComboBox::currentIndexChanged, this, &GameLogsPanel::showText);
    connect(m_whole, &QPushButton::clicked, this, [this] {
        if (m_current < 0)
            return;
        m_text = readLogTail(m_logs[m_current], std::numeric_limits<qint64>::max() / 2, &m_cut);
        showText();
    });
    connect(m_folder, &QPushButton::clicked, this, [this] {
        if (m_current >= 0 && !m_logs[m_current].path.startsWith(QLatin1String("journal:")))
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_logs[m_current].path).path()));
    });
    connect(m_trash, &QPushButton::clicked, this, [this] {
        if (m_current < 0)
            return;
        const LogFile l = m_logs[m_current];
        if (QMessageBox::question(this, tr("Move to trash"), tr("Move %1 to the trash?").arg(l.path)) != QMessageBox::Yes)
            return;
        if (!QFile::moveToTrash(l.path)) {
            QMessageBox::warning(this, tr("Move to trash"), tr("The trash did not take %1.").arg(l.path));
            return;
        }
        m_logs.removeAt(m_current);
        m_current = -1;
        fillList();
    });
    open(-1);
}

void GameLogsPanel::setScan(const ScanResult *scan, const QList<LogFile> &logs)
{
    m_scan = scan;
    m_logs = logs;
    fillList();
}

void GameLogsPanel::reload()
{
    if (!m_scan || m_finder.isRunning())
        return;
    const ScanResult scan = *m_scan;
    m_finder.setFuture(QtConcurrent::run([scan] { return findGameLogs(scan, QDir::homePath()); }));
}

void GameLogsPanel::showApp(quint32 appid)
{
    m_only = appid;
    fillList();
}

QString GameLogsPanel::gameName(quint32 appid) const
{
    if (!appid)
        return {};
    QString name = m_scan ? m_scan->appNames.value(appid) : QString();
    if (m_scan)
        for (const AppEntry &a : m_scan->apps)
            if (a.appid == appid && a.status != AppStatus::Unmanaged)
                name = a.name;
    return name.isEmpty() ? tr("AppID %1").arg(appid) : name;
}

void GameLogsPanel::fillList()
{
    const QString keep = m_current >= 0 && m_current < m_logs.size() ? m_logs[m_current].path : QString();
    const QSignalBlocker b(m_list);
    m_list->clear();
    QHash<int, QTreeWidgetItem *> groups;
    QTreeWidgetItem *select = nullptr;
    int shown = 0;
    for (int i = 0; i < m_logs.size(); ++i) {
        const LogFile &l = m_logs[i];
        if (m_only && l.appid != m_only)
            continue;
        QTreeWidgetItem *&g = groups[l.kind];
        if (!g) {
            g = new QTreeWidgetItem(m_list, {kindTitle(l.kind)});
            QFont f = g->font(0);
            f.setBold(true);
            g->setFont(0, f);
            g->setFirstColumnSpanned(true);
            g->setExpanded(true);
        }
        const QString name = l.appid ? QStringLiteral("%1 — %2").arg(gameName(l.appid), l.title) : l.title;
        // Today's logs by the time, older ones by the day: the name keeps the room. The whole stamp is in the tooltip.
        QString changed;
        if (l.modified.isValid())
            changed = l.modified.date() == QDate::currentDate() ? QLocale().toString(l.modified.time(), QLocale::ShortFormat)
                                                                : QLocale().toString(l.modified.date(), QLocale::ShortFormat);
        auto *it = new QTreeWidgetItem(g, {name, changed, l.size >= 0 ? formatBytes(l.size) : QString()});
        it->setData(0, Qt::UserRole, i);
        it->setToolTip(0, l.path);
        if (l.modified.isValid())
            it->setToolTip(1, QLocale().toString(l.modified, QLocale::LongFormat));
        if (l.path == keep)
            select = it;
        ++shown;
    }
    m_onlyLabel->setText(m_only ? tr("Logs of <b>%1</b>").arg(esc(gameName(m_only))) : tr("%n log(s)", nullptr, shown));
    m_showAll->setVisible(m_only);
    if (m_only && !shown) {
        auto *none = new QTreeWidgetItem(m_list, {tr("No logs of this game yet. Turn Proton logs on above, start the game, "
                                                     "then look again.")});
        none->setFirstColumnSpanned(true);
        none->setFlags(Qt::ItemIsEnabled);
    }
    if (select)
        m_list->setCurrentItem(select);
    else
        open(-1);
}

void GameLogsPanel::open(int index)
{
    m_current = index;
    const bool has = index >= 0 && index < m_logs.size();
    m_search->setEnabled(has);
    m_level->setEnabled(has);
    m_folder->setEnabled(has && !m_logs[index].path.startsWith(QLatin1String("journal:")));
    m_trash->setEnabled(has && (m_logs[index].kind == LogFile::Proton || m_logs[index].kind == LogFile::Graphics));
    if (!has) {
        m_title->setText(tr("Pick a log on the left"));
        m_summary->setText(tr("Proton's logs tell why a Windows game did not start or crashed: missing DLLs, unhandled "
                              "exceptions, Vulkan errors. DXVK's and VKD3D's logs sit next to the game's program. Steam's "
                              "say which Proton it picked and how downloads went."));
        m_text.clear();
        m_whole->hide();
        m_view->clear();
        return;
    }
    const LogFile &l = m_logs[index];
    m_title->setText(l.appid ? QStringLiteral("%1 — %2").arg(gameName(l.appid), l.title) : l.title);
    m_text = readLogTail(l, kTail, &m_cut);
    // For Proton: what most often explains a failure, before the thousands of lines.
    if (l.kind == LogFile::Proton) {
        const ProtonSummary s = summarizeProtonLog(m_text);
        QStringList parts;
        // One arg() call: a name from the log could hold "%2" and take the next number's place.
        parts << tr("%1 · %2 error(s), %3 warning(s), %4 fixme(s)")
                     .arg(s.proton.isEmpty() ? tr("Proton version not in the log") : esc(s.proton), QString::number(s.errors),
                          QString::number(s.warnings), QString::number(s.fixmes));
        auto list = [](const QString &title, const QStringList &items, const QString &hint) {
            if (items.isEmpty())
                return QString();
            QString h = QStringLiteral("<b>%1</b>").arg(title);
            if (!hint.isEmpty())
                h += QStringLiteral(" <small>%1</small>").arg(hint);
            h += QStringLiteral("<br><code>");
            QStringList e;
            for (const QString &i : items)
                e << esc(i);
            return h + e.join(QStringLiteral("<br>")) + QStringLiteral("</code>");
        };
        const QString dlls = list(tr("Missing libraries:"), s.missingDlls,
                                  tr("often fixed with protontricks (e.g. vcrun2022) or another Proton version"));
        const QString crashes = list(tr("Crashes:"), s.crashes, QString());
        const QString gfx = list(tr("Graphics (Vulkan, DXVK, VKD3D):"), s.graphics,
                                 tr("check the GPU driver, or try PROTON_USE_WINED3D=1"));
        const QString other = list(tr("Most frequent other errors:"), s.other, QString());
        for (const QString &x : {dlls, crashes, gfx, other})
            if (!x.isEmpty())
                parts << x;
        if (dlls.isEmpty() && crashes.isEmpty() && gfx.isEmpty())
            parts << tr("No missing libraries, crashes or graphics errors found.");
        m_summary->setText(parts.join(QStringLiteral("<br><br>")));
        m_summary->show();
    } else if (l.kind == LogFile::Service && m_text.trimmed().isEmpty()) {
        m_summary->setText(tr("Nothing yet: the service has not run, or has had nothing to say."));
        m_summary->show();
    } else {
        m_summary->hide();
    }
    showText();
}

void GameLogsPanel::showText()
{
    const int level = m_level->currentData().toInt();
    const QString find = m_search->text();
    QByteArray out;
    int lines = 0, kept = 0;
    for (const QByteArray &line : m_text.split('\n')) {
        ++lines;
        if (level > 0) {
            const LineLevel lv = lineLevel(line);
            if (lv != LineLevel::Error && (level == 2 || lv != LineLevel::Warning))
                continue;
        }
        if (!find.isEmpty() && !QString::fromUtf8(line).contains(find, Qt::CaseInsensitive))
            continue;
        out += line;
        out += '\n';
        ++kept;
    }
    m_view->setPlainText(QString::fromUtf8(out));
    m_whole->setVisible(m_cut);
    m_whole->setToolTip(tr("Only the last %1 are shown; the whole log may be slow to show.").arg(formatBytes(kTail)));
    if (level > 0 || !find.isEmpty())
        emit status(tr("%1 of %2 lines").arg(kept).arg(lines));
    m_view->moveCursor(QTextCursor::End);
}

void GameLogsPanel::updateSessionNote()
{
    m_sessionNote->setVisible(service::protonLogsForEveryGame() && !service::protonLogsInThisSession());
}

