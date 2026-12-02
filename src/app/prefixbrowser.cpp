// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "prefixbrowser.h"

#include "fsops.h"
#include "mounts.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

using namespace slc;

namespace {

// Files Windows would run; opening them from here could start them under Wine.
bool runnable(const QString &path)
{
    static const QStringList ext{QStringLiteral("exe"), QStringLiteral("bat"), QStringLiteral("cmd"), QStringLiteral("msi"),
                                 QStringLiteral("com"), QStringLiteral("lnk"), QStringLiteral("reg"), QStringLiteral("scr")};
    return ext.contains(QFileInfo(path).suffix().toLower());
}

// Windows paths ignore case; Linux does not. Finds the real spelling of each part.
QString matchCase(const QString &base, const QStringList &parts)
{
    QString path = base;
    for (const QString &part : parts) {
        if (part.isEmpty() || part == QLatin1String("."))
            continue;
        if (part == QLatin1String("..")) {
            path = QFileInfo(path).path();
            continue;
        }
        QString found;
        if (QFileInfo::exists(path + QLatin1Char('/') + part)) {
            found = part;
        } else {
            for (const QString &e : QDir(path).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
                if (e.compare(part, Qt::CaseInsensitive) == 0) {
                    found = e;
                    break;
                }
        }
        if (found.isEmpty())
            return {};
        path += QLatin1Char('/') + found;
    }
    return path;
}

} // namespace

PrefixBrowser::PrefixBrowser(const QString &prefixPath, quint32 appid, const QString &appName, LocalDb *db, QWidget *parent)
    : QDialog(parent), m_prefix(QDir::cleanPath(prefixPath)), m_appid(appid), m_appName(appName), m_db(db)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("Prefix of %1").arg(appName));
    m_pfx = resolvePath(m_prefix + QStringLiteral("/pfx"));

    m_back = new QPushButton(QIcon::fromTheme(QStringLiteral("go-previous")), QString());
    m_back->setToolTip(tr("Back"));
    if (m_back->icon().isNull())
        m_back->setText(QStringLiteral("←"));
    auto *up = new QPushButton(QIcon::fromTheme(QStringLiteral("go-up")), QString());
    up->setToolTip(tr("Up one folder"));
    if (up->icon().isNull())
        up->setText(QStringLiteral("↑"));
    m_address = new QLineEdit;
    m_address->setToolTip(tr("Type a Windows path such as C:\\users\\steamuser\\Documents and press Enter"));
    m_searchBox = new QLineEdit;
    m_searchBox->setPlaceholderText(tr("Search here and below"));
    m_searchBox->setClearButtonEnabled(true);
    m_searchBox->setMaximumWidth(260);
    auto *top = new QHBoxLayout;
    top->addWidget(m_back);
    top->addWidget(up);
    top->addWidget(m_address, 1);
    top->addWidget(m_searchBox);

    m_places = new QListWidget;
    m_places->setMaximumWidth(260);

    m_model = new QFileSystemModel(this);
    m_model->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    m_model->setReadOnly(true);
    m_view = new QTreeView;
    m_view->setModel(m_model);
    m_view->setRootIsDecorated(false);
    m_view->setItemsExpandable(false);
    m_view->setSortingEnabled(true);
    m_view->sortByColumn(0, Qt::AscendingOrder);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->header()->setSectionResizeMode(0, QHeaderView::Stretch);

    m_results = new QListWidget;
    m_results->hide();

    auto *right = new QWidget;
    auto *rl = new QVBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->addWidget(m_view, 3);
    rl->addWidget(m_results, 1);
    auto *split = new QSplitter;
    split->addWidget(m_places);
    split->addWidget(right);
    split->setStretchFactor(1, 1);

    m_newFolder = new QPushButton(QIcon::fromTheme(QStringLiteral("folder-new")), tr("New folder"));
    m_copyIn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-import")), tr("Copy files here…"));
    auto *manager = new QPushButton(QIcon::fromTheme(QStringLiteral("system-file-manager")), tr("Open in file manager"));
    m_state = new QLabel;
    m_state->setWordWrap(true);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(m_newFolder);
    bottom->addWidget(m_copyIn);
    bottom->addWidget(manager);
    bottom->addWidget(m_state, 1);

    auto *lay = new QVBoxLayout(this);
    lay->addLayout(top);
    lay->addWidget(split, 1);
    lay->addLayout(bottom);
    resize(1100, 680);

    connect(m_back, &QPushButton::clicked, this, &PrefixBrowser::goBack);
    connect(up, &QPushButton::clicked, this, &PrefixBrowser::goUp);
    connect(m_address, &QLineEdit::returnPressed, this, &PrefixBrowser::addressEntered);
    connect(m_searchBox, &QLineEdit::returnPressed, this, &PrefixBrowser::search);
    connect(m_searchBox, &QLineEdit::textChanged, this, [this](const QString &t) {
        if (t.isEmpty())
            m_results->hide();
    });
    connect(&m_searchWatcher, &QFutureWatcher<QStringList>::finished, this, &PrefixBrowser::searchDone);
    connect(m_view, &QTreeView::activated, this, &PrefixBrowser::activated);
    connect(m_view, &QWidget::customContextMenuRequested, this, &PrefixBrowser::contextMenu);
    connect(m_places, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) { go(it->data(Qt::UserRole).toString()); });
    connect(m_places, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) { go(it->data(Qt::UserRole).toString()); });
    connect(m_results, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) {
        const QString p = it->data(Qt::UserRole).toString();
        go(QFileInfo(p).path());
        m_view->setCurrentIndex(m_model->index(p));
    });
    connect(m_newFolder, &QPushButton::clicked, this, &PrefixBrowser::newFolder);
    connect(m_copyIn, &QPushButton::clicked, this, &PrefixBrowser::copyInto);
    connect(manager, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(m_current)); });

    readDrives();
    const QString c = m_drives.value(QLatin1Char('C'));
    go(c.isEmpty() ? m_pfx : c);
}

void PrefixBrowser::readDrives()
{
    m_places->clear();
    const QDir dd(m_pfx + QStringLiteral("/dosdevices"));
    for (const QFileInfo &fi : dd.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System)) {
        const QString n = fi.fileName();
        if (n.size() != 2 || n[1] != QLatin1Char(':') || !n[0].isLetter() || !fi.isSymLink())
            continue;
        const QString target = resolvePath(fi.absoluteFilePath());
        if (!QFileInfo(target).isDir())
            continue;
        m_drives.insert(n[0].toUpper(), target);
    }
    for (auto it = m_drives.constBegin(); it != m_drives.constEnd(); ++it) {
        QString label = QStringLiteral("%1:").arg(it.key());
        if (it.value() == QLatin1String("/"))
            label += tr("  (whole Linux system, read-only here)");
        else if (!insidePrefix(it.value()))
            label += QStringLiteral("  (%1)").arg(it.value());
        auto *item = new QListWidgetItem(QIcon::fromTheme(QStringLiteral("drive-harddisk")), label);
        item->setData(Qt::UserRole, it.value());
        item->setToolTip(it.value());
        m_places->addItem(item);
    }
    const QString c = m_drives.value(QLatin1Char('C'), m_pfx + QStringLiteral("/drive_c"));
    const QString user = c + QStringLiteral("/users/steamuser");
    const QList<QPair<QString, QString>> places{
        {tr("Documents"), user + QStringLiteral("/Documents")},
        {tr("My Games"), user + QStringLiteral("/Documents/My Games")},
        {tr("Saved Games"), user + QStringLiteral("/Saved Games")},
        {tr("AppData\\Roaming"), user + QStringLiteral("/AppData/Roaming")},
        {tr("AppData\\Local"), user + QStringLiteral("/AppData/Local")},
        {tr("AppData\\LocalLow"), user + QStringLiteral("/AppData/LocalLow")},
        {tr("Program Files"), c + QStringLiteral("/Program Files")},
        {tr("Program Files (x86)"), c + QStringLiteral("/Program Files (x86)")},
        {tr("Prefix folder (Linux)"), m_prefix},
    };
    for (const auto &p : places) {
        if (!QFileInfo(p.second).isDir())
            continue;
        auto *item = new QListWidgetItem(QIcon::fromTheme(QStringLiteral("folder")), p.first);
        item->setData(Qt::UserRole, p.second);
        item->setToolTip(toWindows(p.second));
        m_places->addItem(item);
    }
}

QString PrefixBrowser::toWindows(const QString &linuxPath) const
{
    const QString p = QDir::cleanPath(linuxPath);
    QChar bestDrive;
    QString bestRoot;
    for (auto it = m_drives.constBegin(); it != m_drives.constEnd(); ++it) {
        const QString root = it.value();
        const bool under = root == QLatin1String("/") ? true : (p == root || p.startsWith(root + QLatin1Char('/')));
        if (under && root.size() > bestRoot.size()) {
            bestRoot = root;
            bestDrive = it.key();
        }
    }
    if (bestDrive.isNull())
        return p;
    QString rest = bestRoot == QLatin1String("/") ? p.mid(1) : p.mid(bestRoot.size() + 1);
    rest.replace(QLatin1Char('/'), QLatin1Char('\\'));
    return QStringLiteral("%1:\\%2").arg(bestDrive, rest);
}

QString PrefixBrowser::toLinux(const QString &windowsPath) const
{
    QString w = windowsPath.trimmed();
    if (w.startsWith(QLatin1Char('/')))
        return QFileInfo(w).exists() ? QDir::cleanPath(w) : QString(); // a Linux path typed directly
    if (w.size() < 2 || w[1] != QLatin1Char(':'))
        return {};
    const QString root = m_drives.value(w[0].toUpper());
    if (root.isEmpty())
        return {};
    w = w.mid(2);
    w.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return matchCase(root, w.split(QLatin1Char('/'), Qt::SkipEmptyParts));
}

bool PrefixBrowser::insidePrefix(const QString &path) const
{
    const QString p = resolvePath(path);
    return p == m_pfx || p.startsWith(m_pfx + QLatin1Char('/'));
}

void PrefixBrowser::go(const QString &linuxPath, bool remember)
{
    if (linuxPath.isEmpty() || !QFileInfo(linuxPath).isDir())
        return;
    if (remember && !m_current.isEmpty() && m_current != linuxPath)
        m_history << m_current;
    m_current = QDir::cleanPath(linuxPath);
    m_model->setRootPath(m_current);
    m_view->setRootIndex(m_model->index(m_current));
    m_address->setText(toWindows(m_current));
    m_results->hide();
    updateState();
}

void PrefixBrowser::updateState()
{
    const bool writable = insidePrefix(m_current);
    m_newFolder->setEnabled(writable);
    m_copyIn->setEnabled(writable);
    m_back->setEnabled(!m_history.isEmpty());
    m_state->setText(writable ? tr("<small>%1</small>").arg(m_current.toHtmlEscaped())
                              : tr("<small><b>Outside the prefix</b> — you can look, but changes are only allowed "
                                   "inside it.<br>%1</small>").arg(m_current.toHtmlEscaped()));
}

void PrefixBrowser::goBack()
{
    if (!m_history.isEmpty())
        go(m_history.takeLast(), false);
}

void PrefixBrowser::goUp()
{
    if (m_current != QLatin1String("/"))
        go(QFileInfo(m_current).path());
}

void PrefixBrowser::addressEntered()
{
    const QString p = toLinux(m_address->text());
    if (p.isEmpty() || !QFileInfo(p).isDir()) {
        m_state->setText(tr("<b>No such folder:</b> %1").arg(m_address->text().toHtmlEscaped()));
        return;
    }
    go(p);
}

void PrefixBrowser::activated(const QModelIndex &index)
{
    const QString p = m_model->filePath(index);
    if (QFileInfo(p).isDir()) {
        go(p);
    } else if (runnable(p)) {
        QMessageBox::information(this, tr("Not opened"),
                                 tr("%1 is a Windows program or script. CAIRN does not start it; run the game "
                                    "from Steam instead.").arg(QFileInfo(p).fileName()));
    } else {
        QDesktopServices::openUrl(QUrl::fromLocalFile(p));
    }
}

void PrefixBrowser::search()
{
    const QString needle = m_searchBox->text().trimmed();
    if (needle.isEmpty())
        return;
    if (m_searchCancel)
        m_searchCancel->store(true);
    m_searchWatcher.waitForFinished();
    m_searchCancel = std::make_shared<std::atomic_bool>(false);
    const QString root = m_current;
    auto cancel = m_searchCancel;
    m_results->clear();
    m_results->addItem(tr("Searching…"));
    m_results->show();
    m_searchWatcher.setFuture(QtConcurrent::run([root, needle, cancel] {
        QStringList hits;
        // Never walk into the drive links (z: is the whole system).
        QDirIterator it(root, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System | QDir::NoSymLinks,
                        QDirIterator::Subdirectories);
        while (it.hasNext() && hits.size() < 2000 && !cancel->load()) {
            const QString f = it.next();
            if (it.fileName().contains(needle, Qt::CaseInsensitive))
                hits << f;
        }
        return hits;
    }));
}

void PrefixBrowser::searchDone()
{
    const QStringList hits = m_searchWatcher.result();
    m_results->clear();
    if (hits.isEmpty())
        m_results->addItem(tr("Nothing found."));
    for (const QString &h : hits) {
        auto *item = new QListWidgetItem(QIcon::fromTheme(QFileInfo(h).isDir() ? QStringLiteral("folder") : QStringLiteral("text-x-generic")),
                                         toWindows(h));
        item->setData(Qt::UserRole, h);
        m_results->addItem(item);
    }
    if (hits.size() >= 2000)
        m_results->addItem(tr("Stopped after 2000 results."));
}

QStringList PrefixBrowser::selectedPaths() const
{
    QStringList out;
    for (const QModelIndex &i : m_view->selectionModel()->selectedRows(0))
        out << m_model->filePath(i);
    return out;
}

void PrefixBrowser::contextMenu(const QPoint &pos)
{
    const QModelIndex idx = m_view->indexAt(pos);
    if (idx.isValid() && !m_view->selectionModel()->isSelected(idx))
        m_view->setCurrentIndex(idx);
    const QStringList sel = selectedPaths();
    QMenu menu(this);
    if (!sel.isEmpty()) {
        const QString first = sel.first();
        menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), tr("Copy Windows path"), this,
                       [this, first] { QApplication::clipboard()->setText(toWindows(first)); });
        menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), tr("Copy Linux path"), this,
                       [first] { QApplication::clipboard()->setText(first); });
        menu.addSeparator();
        const bool writable = insidePrefix(m_current);
        QAction *ren = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-rename")), tr("Rename…"), this, &PrefixBrowser::renameSelected);
        ren->setEnabled(writable && sel.size() == 1);
        QAction *del = menu.addAction(QIcon::fromTheme(QStringLiteral("user-trash")), tr("Move to trash…"), this, &PrefixBrowser::trashSelected);
        del->setEnabled(writable);
    }
    menu.addSeparator();
    QAction *nf = menu.addAction(QIcon::fromTheme(QStringLiteral("folder-new")), tr("New folder…"), this, &PrefixBrowser::newFolder);
    nf->setEnabled(insidePrefix(m_current));
    menu.exec(m_view->viewport()->mapToGlobal(pos));
}

void PrefixBrowser::log(const QString &what, const QString &source, const QString &target, bool ok, const QString &message)
{
    if (!m_db)
        return;
    Operation op;
    op.action = QStringLiteral("prefix-file");
    op.appid = m_appid;
    op.app = m_appName;
    op.source = source;
    op.target = target;
    op.method = what;
    op.ok = ok;
    op.message = message;
    m_db->add(op);
}

void PrefixBrowser::newFolder()
{
    if (!insidePrefix(m_current))
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("New folder"), tr("Name:"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    if (name.contains(QLatin1Char('/')) || name == QLatin1String("..")) {
        QMessageBox::warning(this, tr("New folder"), tr("A folder name cannot contain / or be \"..\"."));
        return;
    }
    const QString path = m_current + QLatin1Char('/') + name;
    const bool done = QDir().mkdir(path);
    log(QStringLiteral("new folder"), QString(), path, done, done ? QString() : tr("could not create"));
    if (!done)
        QMessageBox::warning(this, tr("New folder"), tr("Could not create %1.").arg(toWindows(path)));
}

void PrefixBrowser::renameSelected()
{
    const QStringList sel = selectedPaths();
    if (sel.size() != 1 || !insidePrefix(sel.first()))
        return;
    const QString from = sel.first();
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Rename"), tr("New name:"), QLineEdit::Normal,
                                               QFileInfo(from).fileName(), &ok).trimmed();
    if (!ok || name.isEmpty() || name == QFileInfo(from).fileName())
        return;
    if (name.contains(QLatin1Char('/')) || name == QLatin1String("..")) {
        QMessageBox::warning(this, tr("Rename"), tr("A name cannot contain / or be \"..\"."));
        return;
    }
    const QString to = QFileInfo(from).path() + QLatin1Char('/') + name;
    QString err;
    const bool done = renamePath(from, to, &err);
    log(QStringLiteral("rename"), from, to, done, err);
    if (!done)
        QMessageBox::warning(this, tr("Rename"), err);
}

void PrefixBrowser::trashSelected()
{
    const QStringList sel = selectedPaths();
    if (sel.isEmpty())
        return;
    for (const QString &p : sel)
        if (!insidePrefix(p))
            return;
    QStringList names;
    for (const QString &p : sel)
        names << toWindows(p);
    QMessageBox mb(QMessageBox::Question, tr("Move to trash"),
                   tr("Move %n item(s) to the trash? You can restore them from there.", nullptr, int(sel.size())),
                   QMessageBox::Cancel, this);
    mb.setDetailedText(names.join(QLatin1Char('\n')));
    QPushButton *go = mb.addButton(tr("Move to trash"), QMessageBox::DestructiveRole);
    mb.setDefaultButton(QMessageBox::Cancel);
    mb.exec();
    if (mb.clickedButton() != go)
        return;
    QStringList failed;
    for (const QString &p : sel) {
        QString where;
        const bool done = QFile::moveToTrash(p, &where);
        log(QStringLiteral("trash"), p, where, done, done ? QString() : tr("the trash refused it"));
        if (!done)
            failed << toWindows(p);
    }
    if (!failed.isEmpty())
        QMessageBox::warning(this, tr("Move to trash"),
                             tr("These could not be moved to the trash and were left as they are:\n%1").arg(failed.join(QLatin1Char('\n'))));
}

void PrefixBrowser::copyInto()
{
    if (!insidePrefix(m_current))
        return;
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Copy files into %1").arg(toWindows(m_current)), QDir::homePath());
    QStringList skipped;
    for (const QString &f : files) {
        const QString to = m_current + QLatin1Char('/') + QFileInfo(f).fileName();
        if (QFileInfo::exists(to)) {
            skipped << QFileInfo(f).fileName();
            continue;
        }
        const bool done = QFile::copy(f, to);
        log(QStringLiteral("copy in"), f, to, done, QString());
        if (!done)
            skipped << QFileInfo(f).fileName();
    }
    if (!skipped.isEmpty())
        QMessageBox::information(this, tr("Copy files here"),
                                 tr("Not copied (a file with that name is already here, or copying failed):\n%1")
                                     .arg(skipped.join(QLatin1Char('\n'))));
}
