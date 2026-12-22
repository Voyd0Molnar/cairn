// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "scanner.h"

#include "appinfo.h"
#include "vdf.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>

namespace slc {

namespace {

constexpr quint32 kShortcutBase = 0x80000000u;

bool isToolName(const QString &name, quint32 appid)
{
    if (appid == 228980) // Steamworks Common Redistributables
        return true;
    return name.startsWith(QLatin1String("Proton"))
        || name.startsWith(QLatin1String("Steam Linux Runtime"))
        || name.startsWith(QLatin1String("Steamworks Common"));
}

QDateTime fromUnix(const QString &s)
{
    bool ok = false;
    const qint64 v = s.toLongLong(&ok);
    return (ok && v > 0) ? QDateTime::fromSecsSinceEpoch(v) : QDateTime();
}

QString readFirstLine(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readLine(256)).trimmed();
}

class Scanner {
public:
    explicit Scanner(const ScanOptions &o) : m_opt(o) {}

    ScanResult run()
    {
        const QString home = m_opt.home.isEmpty() ? QDir::homePath() : m_opt.home;
        m_mounts = m_opt.mountInfo.isEmpty() ? MountTable::fromSystem()
                                             : MountTable::fromMountInfo(m_opt.mountInfo);
        r.roots = locateSteamRoots(home, m_opt.extraRoots);
        if (r.roots.isEmpty())
            problem(Problem::Error, QStringLiteral("Steam"),
                    QStringLiteral("No Steam installation found (looked in ~/.local/share/Steam, "
                                   "~/.steam, Flatpak and Snap locations)."),
                    home);

        for (const SteamRoot &root : r.roots) {
            readLibraryFolders(root);
            readShortcuts(root);
        }
        for (int i = 0; i < r.libraries.size(); ++i) {
            if (r.libraries[i].available)
                readManifests(i);
        }
        resolveManifests();
        for (int i = 0; i < r.libraries.size(); ++i) {
            if (!r.libraries[i].available)
                continue;
            readDataDirs(i, QStringLiteral("compatdata"), ItemKind::Prefix);
            readDataDirs(i, QStringLiteral("shadercache"), ItemKind::ShaderCache);
            readDataDirs(i, QStringLiteral("workshop/content"), ItemKind::Workshop);
            readDataDirs(i, QStringLiteral("downloading"), ItemKind::Download);
        }
        readAppNames();
        for (auto it = m_appInfo.constBegin(); it != m_appInfo.constEnd(); ++it)
            r.appNames.insert(it.key(), it->name);
        for (int i = 0; i < r.libraries.size(); ++i)
            if (r.libraries[i].available)
                readCommon(i);
        classify();
        std::sort(r.apps.begin(), r.apps.end(), [](const AppEntry &a, const AppEntry &b) {
            const int c = a.name.compare(b.name, Qt::CaseInsensitive);
            return c != 0 ? c < 0 : a.appid < b.appid;
        });
        r.finished = QDateTime::currentDateTime();
        return std::move(r);
    }

private:
    static QString codeOf(const QString &category)
    {
        static const QHash<QString, QString> codes{
            {QCoreApplication::translate("slc", "Library unavailable"), QStringLiteral("library-unavailable")},
            {QCoreApplication::translate("slc", "Leftover data"), QStringLiteral("leftover")},
            {QCoreApplication::translate("slc", "Duplicate install"), QStringLiteral("duplicate-install")},
            {QCoreApplication::translate("slc", "Missing files"), QStringLiteral("missing-files")},
            {QCoreApplication::translate("slc", "Unreadable file"), QStringLiteral("unreadable-file")},
            {QCoreApplication::translate("slc", "Unexpected entry"), QStringLiteral("unexpected-entry")},
            {QStringLiteral("Steam"), QStringLiteral("no-steam")}};
        return codes.value(category);
    }

    void problem(Problem::Severity s, const QString &cat, const QString &msg, const QString &path = {},
                 quint32 appid = 0)
    {
        // The code is the untranslated category, so it can be matched on whatever the language.
        r.problems.append({s, cat, msg, path, appid, codeOf(cat)});
    }

    AppEntry &app(quint32 appid)
    {
        auto it = m_index.constFind(appid);
        if (it != m_index.constEnd())
            return r.apps[*it];
        AppEntry e;
        e.appid = appid;
        r.apps.append(e);
        m_index.insert(appid, int(r.apps.size() - 1));
        return r.apps.last();
    }

    void addLibrary(const QString &rawPath, const QString &root, const QString &label,
                    const QList<quint32> &apps)
    {
        const QString path = QDir::cleanPath(rawPath);
        const QString resolved = resolvePath(path);
        for (Library &l : r.libraries) {
            if (l.resolved == resolved) {
                for (quint32 a : apps)
                    if (!l.listedApps.contains(a))
                        l.listedApps.append(a);
                return;
            }
        }
        Library l;
        l.path = path;
        l.resolved = resolved;
        l.steamRoot = root;
        l.label = label;
        l.listedApps = apps;
        const QFileInfo dir(path);
        const QFileInfo steamapps(path + QStringLiteral("/steamapps"));
        if (!dir.exists())
            l.unavailableReason = QCoreApplication::translate("slc", "the folder does not exist (disk not mounted, or the library was removed)");
        else if (!steamapps.isDir())
            l.unavailableReason = QCoreApplication::translate("slc", "there is no steamapps folder in it");
        else if (!steamapps.isReadable() || !steamapps.isExecutable())
            l.unavailableReason = QCoreApplication::translate("slc", "no permission to read steamapps");
        else
            l.available = true;
        if (l.available) {
            l.mount = m_mounts.find(path);
            l.space = spaceFor(path);
        } else {
            problem(Problem::Warning, QCoreApplication::translate("slc", "Library unavailable"),
                    QCoreApplication::translate("slc", "Library listed by Steam is unavailable: %1. Steam lists %2 app(s) there.")
                        .arg(l.unavailableReason, QString::number(apps.size())),
                    path);
        }
        r.libraries.append(l);
    }

    void readLibraryFolders(const SteamRoot &root)
    {
        QString file = root.path + QStringLiteral("/steamapps/libraryfolders.vdf");
        if (!QFileInfo::exists(file))
            file = root.path + QStringLiteral("/config/libraryfolders.vdf");
        // The root is always a library, even when the file is missing or broken.
        bool rootListed = false;
        const vdf::ParseResult pr = vdf::parseTextFile(file);
        if (!pr.root) {
            problem(Problem::Error, QCoreApplication::translate("slc", "Unreadable file"),
                    QCoreApplication::translate("slc", "Cannot read library list: %1 (line %2)").arg(pr.error, QString::number(pr.line)), file);
        } else if (const vdf::Node *lf = pr.root->child(QStringLiteral("libraryfolders"))) {
            for (const vdf::Node &n : lf->children) {
                bool numeric = false;
                n.key.toInt(&numeric);
                if (!numeric)
                    continue; // "contentstatsid" and similar
                QString path;
                QString label;
                QList<quint32> apps;
                if (n.isObject) {
                    path = n.str(QStringLiteral("path"));
                    label = n.str(QStringLiteral("label"));
                    if (const vdf::Node *a = n.child(QStringLiteral("apps")))
                        for (const vdf::Node &x : a->children)
                            apps.append(x.key.toUInt());
                } else {
                    path = n.value; // pre-2021 format: "1" "/path"
                }
                if (path.isEmpty())
                    continue;
                if (resolvePath(path) == resolvePath(root.path))
                    rootListed = true;
                addLibrary(path, root.path, label, apps);
            }
        }
        if (!rootListed)
            addLibrary(root.path, root.path, {}, {});
    }

    void readShortcuts(const SteamRoot &root)
    {
        const QDir userdata(root.path + QStringLiteral("/userdata"));
        for (const QString &user : userdata.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString file = userdata.filePath(user + QStringLiteral("/config/shortcuts.vdf"));
            if (!QFileInfo::exists(file))
                continue;
            const vdf::ParseResult pr = vdf::parseBinaryFile(file);
            if (!pr.root) {
                problem(Problem::Warning, QCoreApplication::translate("slc", "Unreadable file"),
                        QCoreApplication::translate("slc", "Cannot read non-Steam shortcuts: %1").arg(pr.error), file);
                continue;
            }
            const vdf::Node *list = pr.root->child(QStringLiteral("shortcuts"));
            if (!list)
                continue;
            for (const vdf::Node &s : list->children) {
                const vdf::Node *id = s.child(QStringLiteral("appid"));
                if (!id)
                    continue;
                const quint32 appid = quint32(id->value.toLongLong()); // stored as signed int32
                QString name = s.str(QStringLiteral("AppName"));
                if (name.isEmpty())
                    name = s.str(QStringLiteral("Exe"));
                m_shortcuts.insert(appid, name);
            }
        }
    }

    struct Manifest {
        int lib = -1;
        QString file;
        QString name, installDir, buildId;
        qint64 sizeOnDisk = -1;
        quint32 stateFlags = 0;
        QDateTime lastUpdated, lastPlayed;
    };

    void readManifests(int lib)
    {
        const QDir dir(r.libraries[lib].steamapps());
        const QStringList files = dir.entryList({QStringLiteral("appmanifest_*.acf")}, QDir::Files);
        for (const QString &fn : files) {
            const QString file = dir.filePath(fn);
            const vdf::ParseResult pr = vdf::parseTextFile(file);
            const vdf::Node *st = pr.root ? pr.root->child(QStringLiteral("AppState")) : nullptr;
            if (!st) {
                problem(Problem::Error, QCoreApplication::translate("slc", "Unreadable file"),
                        QCoreApplication::translate("slc", "Cannot read app manifest: %1")
                            .arg(pr.error.isEmpty() ? QCoreApplication::translate("slc", "no AppState block") : pr.error),
                        file);
                continue;
            }
            bool ok = false;
            const quint32 appid = st->str(QStringLiteral("appid")).toUInt(&ok);
            if (!ok) {
                problem(Problem::Error, QCoreApplication::translate("slc", "Unreadable file"),
                        QCoreApplication::translate("slc", "App manifest has no valid appid"), file);
                continue;
            }
            Manifest m;
            m.lib = lib;
            m.file = file;
            m.name = st->str(QStringLiteral("name"));
            m.installDir = st->str(QStringLiteral("installdir"));
            m.buildId = st->str(QStringLiteral("buildid"));
            m.sizeOnDisk = st->str(QStringLiteral("SizeOnDisk"), QStringLiteral("-1")).toLongLong();
            m.stateFlags = st->str(QStringLiteral("StateFlags")).toUInt();
            m.lastUpdated = fromUnix(st->str(QStringLiteral("LastUpdated")));
            m.lastPlayed = fromUnix(st->str(QStringLiteral("LastPlayed")));
            m_manifests[appid].append(m);
            if (!m.installDir.isEmpty())
                m_claimed[lib].insert(m.installDir);
        }
    }

    // When two libraries both hold a manifest for one app, the library list in
    // libraryfolders.vdf says which copy Steam uses.
    void resolveManifests()
    {
        for (auto it = m_manifests.constBegin(); it != m_manifests.constEnd(); ++it) {
            const quint32 appid = it.key();
            const QList<Manifest> &ms = it.value();
            int primary = 0;
            if (ms.size() > 1) {
                QList<int> listed;
                for (int i = 0; i < ms.size(); ++i)
                    if (r.libraries[ms[i].lib].listedApps.contains(appid))
                        listed.append(i);
                if (listed.size() == 1) {
                    primary = listed.first();
                } else {
                    for (int i = 1; i < ms.size(); ++i)
                        if (ms[i].lastUpdated > ms[primary].lastUpdated)
                            primary = i;
                    problem(Problem::Warning, QCoreApplication::translate("slc", "Duplicate install"),
                            QStringLiteral("%1 has manifests in %2 libraries and Steam's library list does "
                                           "not settle which one it uses; showing the most recently updated.")
                                .arg(ms[primary].name, QString::number(ms.size())),
                            ms[primary].file, appid);
                }
            }
            AppEntry &a = app(appid);
            const Manifest &m = ms[primary];
            a.library = m.lib;
            a.name = m.name;
            a.installDir = m.installDir;
            a.sizeOnDisk = m.sizeOnDisk;
            a.stateFlags = m.stateFlags;
            a.buildId = m.buildId;
            a.lastUpdated = m.lastUpdated;
            a.lastPlayed = m.lastPlayed;
            for (int i = 0; i < ms.size(); ++i) {
                DataItem item;
                item.kind = ItemKind::Install;
                item.library = ms[i].lib;
                item.path = r.libraries[ms[i].lib].steamapps() + QStringLiteral("/common/") + ms[i].installDir;
                item.exists = !ms[i].installDir.isEmpty() && QFileInfo(item.path).isDir();
                if (i != primary) {
                    item.leftover = Leftover::StaleManifest;
                    if (!item.exists)
                        continue; // a stray manifest with no files: nothing on disk to show
                    a.notes << QCoreApplication::translate("slc", "Stale manifest: %1").arg(ms[i].file);
                }
                if (i == primary && !item.exists && (m.stateFlags & 4))
                    problem(Problem::Warning, QCoreApplication::translate("slc", "Missing files"),
                            QCoreApplication::translate("slc", "%1 is marked installed but its folder is missing.").arg(m.name),
                            item.path, appid);
                a.items.append(item);
            }
        }
    }

    // All of Steam's cached app info: names for apps without a manifest, the app
    // type, and the install folder name that ties a leftover common/ folder to its app.
    void readAppNames()
    {
        const QSet<quint32> wanted; // empty = every app
        for (const SteamRoot &root : r.roots) {
            const QString file = root.path + QStringLiteral("/appcache");
            const QStringList files = appInfoFiles(root.path);
            QString err;
            const QHash<quint32, AppInfo> got = readAppInfo(files, wanted, &err);
            if (files.isEmpty())
                err = QStringLiteral("it is not there");
            if (!err.isEmpty())
                problem(Problem::Info, QCoreApplication::translate("slc", "Unreadable file"),
                        QStringLiteral("Cannot read app names from Steam's cache: %1. "
                                       "Apps without a manifest are shown by AppID.").arg(err),
                        file);
            for (auto it = got.constBegin(); it != got.constEnd(); ++it)
                if (!m_appInfo.contains(it.key()))
                    m_appInfo.insert(it.key(), it.value());
        }
        for (auto it = m_appInfo.constBegin(); it != m_appInfo.constEnd(); ++it)
            if (!it->installDir.isEmpty() && (it->type == QLatin1String("game") || it->type == QLatin1String("demo")
                                              || it->type == QLatin1String("application") || it->type == QLatin1String("tool")))
                m_byInstallDir.insert(it->installDir, it.key());
    }

    void readDataDirs(int lib, const QString &sub, ItemKind kind)
    {
        const QDir dir(r.libraries[lib].steamapps() + QLatin1Char('/') + sub);
        if (!dir.exists())
            return;
        for (const QString &name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            bool ok = false;
            const quint32 appid = name.toUInt(&ok);
            if (!ok) {
                problem(Problem::Info, QCoreApplication::translate("slc", "Unexpected entry"),
                        QCoreApplication::translate("slc", "Folder name is not an AppID."), dir.filePath(name));
                continue;
            }
            DataItem item;
            item.kind = kind;
            item.path = dir.filePath(name);
            item.library = lib;
            item.exists = true;
            if (kind == ItemKind::Prefix)
                item.protonVersion = readFirstLine(item.path + QStringLiteral("/version"));
            app(appid).items.append(item);
        }
    }

    void readCommon(int lib)
    {
        const QDir dir(r.libraries[lib].steamapps() + QStringLiteral("/common"));
        if (!dir.exists())
            return;
        for (const QString &name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            // Steam keeps controller configs here without a manifest of their own.
            if (m_claimed[lib].contains(name) || name == QLatin1String("Steam Controller Configs"))
                continue;
            DataItem item;
            item.kind = ItemKind::Install;
            item.path = dir.filePath(name);
            item.library = lib;
            item.exists = true;
            item.leftover = Leftover::NoManifest;
            // Steam's app cache tells which app installs into a folder of this name.
            const QList<quint32> owners = m_byInstallDir.values(name);
            if (owners.size() == 1) {
                app(owners.first()).items.append(item);
                continue;
            }
            AppEntry e;
            e.name = name;
            e.kind = AppKind::Unknown;
            e.status = AppStatus::Unmanaged;
            e.items.append(item);
            r.apps.append(e); // not indexed: it has no AppID
        }
    }

    AppKind kindOf(const AppEntry &a) const
    {
        const QString type = m_appInfo.value(a.appid).type;
        if (type == QLatin1String("game") || type == QLatin1String("demo") || type == QLatin1String("application"))
            return AppKind::Game;
        if (!type.isEmpty())
            return AppKind::Tool;
        if (a.library < 0)
            return AppKind::Unknown;
        return isToolName(a.name, a.appid) ? AppKind::Tool : AppKind::Game;
    }

    void classify()
    {
        QHash<quint32, QStringList> unavailableListing;
        for (const Library &l : r.libraries)
            if (!l.available)
                for (quint32 a : l.listedApps)
                    unavailableListing[a].append(l.path);

        for (AppEntry &a : r.apps) {
            if (a.status == AppStatus::Unmanaged)
                continue;
            Leftover dataLeftover = Leftover::None;
            if (a.library >= 0) {
                a.status = AppStatus::Installed;
                a.kind = kindOf(a);
            } else if (a.appid == 0) {
                a.kind = AppKind::SteamInternal;
                a.status = AppStatus::Installed;
                a.name = QCoreApplication::translate("slc", "Steam internal prefix");
                a.notes << QCoreApplication::translate("slc", "AppID 0 is a prefix Steam creates for itself; it belongs to no game.");
            } else if (a.appid >= kShortcutBase) {
                a.kind = AppKind::Shortcut;
                if (m_shortcuts.contains(a.appid)) {
                    a.status = AppStatus::Installed;
                    a.name = m_shortcuts.value(a.appid);
                    a.notes << QCoreApplication::translate("slc", "Non-Steam game added as a shortcut.");
                } else {
                    a.status = AppStatus::NotInstalled;
                    a.name = QCoreApplication::translate("slc", "Removed shortcut");
                    dataLeftover = Leftover::UnknownShortcut;
                }
            } else if (unavailableListing.contains(a.appid)) {
                a.status = AppStatus::Unverifiable;
                a.kind = kindOf(a);
                a.notes << QStringLiteral("Steam lists this app in an unavailable library: %1. "
                                          "Its data here may still be in use.")
                               .arg(unavailableListing.value(a.appid).join(QCoreApplication::translate("slc", ", ")));
            } else {
                a.status = AppStatus::NotInstalled;
                a.kind = kindOf(a);
                dataLeftover = Leftover::NotInstalled;
            }
            a.oslist = m_appInfo.value(a.appid).oslist;
            if (a.name.isEmpty())
                a.name = m_appInfo.value(a.appid).name;
            if (a.name.isEmpty())
                a.name = QCoreApplication::translate("slc", "AppID %1").arg(a.appid);

            for (DataItem &it : a.items) {
                if (it.kind == ItemKind::Install || it.leftover != Leftover::None)
                    continue;
                if (a.status == AppStatus::Installed && a.kind != AppKind::Shortcut
                    && a.kind != AppKind::SteamInternal && it.library != a.library)
                    it.leftover = Leftover::OtherLibrary;
                else if (dataLeftover != Leftover::None)
                    it.leftover = dataLeftover;
            }
            for (const DataItem &it : a.items) {
                if (it.leftover == Leftover::None)
                    continue;
                QString msg = QCoreApplication::translate("slc", "%1 of %2: %3").arg(itemKindText(it.kind), a.name, leftoverText(it.leftover));
                if (it.leftover == Leftover::OtherLibrary)
                    msg += QCoreApplication::translate("slc", " Installed in %1.").arg(r.libraries[a.library].path);
                problem(Problem::Info, QCoreApplication::translate("slc", "Leftover data"), msg, it.path, a.appid);
            }
        }
        for (const AppEntry &a : r.apps)
            if (a.status == AppStatus::Unmanaged)
                problem(Problem::Info, QCoreApplication::translate("slc", "Leftover data"),
                        QCoreApplication::translate("slc", "Folder in common/ that no app manifest claims."), a.items.first().path);
    }

    ScanOptions m_opt;
    MountTable m_mounts;
    ScanResult r;
    QHash<quint32, int> m_index;
    QHash<quint32, QString> m_shortcuts;
    QHash<int, QSet<QString>> m_claimed;
    QHash<quint32, QList<Manifest>> m_manifests;
    QHash<quint32, AppInfo> m_appInfo;
    QMultiHash<QString, quint32> m_byInstallDir;
};

} // namespace

qint64 AppEntry::totalBytes() const
{
    qint64 t = -1;
    for (const DataItem &i : items)
        if (i.bytes >= 0)
            t = (t < 0 ? 0 : t) + i.bytes;
    return t;
}

bool AppEntry::hasLeftovers() const
{
    for (const DataItem &i : items)
        if (i.leftover != Leftover::None)
            return true;
    return false;
}

ScanResult scanSteam(const ScanOptions &opt) { return Scanner(opt).run(); }

void measureSizes(ScanResult &r, const std::atomic_bool *cancel,
                  const std::function<void(int, int, const QString &)> &progress)
{
    QList<DataItem *> todo;
    for (AppEntry &a : r.apps)
        for (DataItem &i : a.items)
            if (i.exists)
                todo.append(&i);
    for (int n = 0; n < todo.size(); ++n) {
        DataItem &i = *todo[n];
        if (progress)
            progress(n, int(todo.size()), i.path);
        if (cancel && cancel->load())
            break;
        const DirSize s = measureDirectory(i.path, cancel);
        i.bytes = s.allocated;
        i.apparentBytes = s.apparent;
        i.files = qMax<qint64>(0, s.files - 1);
        i.sizePartial = s.partial();
        QStringList notes;
        if (s.unreadable)
            notes << QCoreApplication::translate("slc", "%1 entries could not be read").arg(s.unreadable);
        if (s.otherMounts)
            notes << QCoreApplication::translate("slc", "%1 folder(s) on another filesystem not counted").arg(s.otherMounts);
        if (s.cancelled)
            notes << QCoreApplication::translate("slc", "measuring was stopped");
        i.sizeNote = notes.join(QCoreApplication::translate("slc", "; "));
        if (s.unreadable)
            r.problems.append({Problem::Warning, QCoreApplication::translate("slc", "Size incomplete"),
                               QCoreApplication::translate("slc", "Size is incomplete: %1.").arg(i.sizeNote), i.path, 0,
                               QStringLiteral("size-incomplete")});
    }
    if (progress)
        progress(int(todo.size()), int(todo.size()), {});
}

QString stateFlagsText(quint32 f)
{
    static const QList<QPair<quint32, const char *>> bits = {
        {1, QT_TRANSLATE_NOOP("slc", "uninstalled")}, {2, QT_TRANSLATE_NOOP("slc", "update required")}, {4, QT_TRANSLATE_NOOP("slc", "installed")}, {8, QT_TRANSLATE_NOOP("slc", "encrypted")},
        {16, QT_TRANSLATE_NOOP("slc", "locked")}, {32, QT_TRANSLATE_NOOP("slc", "files missing")}, {64, QT_TRANSLATE_NOOP("slc", "running")}, {128, QT_TRANSLATE_NOOP("slc", "files corrupt")},
        {256, QT_TRANSLATE_NOOP("slc", "updating")}, {512, QT_TRANSLATE_NOOP("slc", "update paused")}, {1024, QT_TRANSLATE_NOOP("slc", "update started")}, {2048, QT_TRANSLATE_NOOP("slc", "uninstalling")},
        {4096, QT_TRANSLATE_NOOP("slc", "backup running")}, {65536, QT_TRANSLATE_NOOP("slc", "reconfiguring")}, {131072, QT_TRANSLATE_NOOP("slc", "validating")},
        {262144, QT_TRANSLATE_NOOP("slc", "adding files")}, {524288, QT_TRANSLATE_NOOP("slc", "preallocating")}, {1048576, QT_TRANSLATE_NOOP("slc", "downloading")},
        {2097152, QT_TRANSLATE_NOOP("slc", "staging")}, {4194304, QT_TRANSLATE_NOOP("slc", "committing")}, {8388608, QT_TRANSLATE_NOOP("slc", "update stopping")},
    };
    QStringList out;
    for (const auto &b : bits)
        if (f & b.first)
            out << QCoreApplication::translate("slc", b.second);
    return out.isEmpty() ? QCoreApplication::translate("slc", "unknown") : out.join(QCoreApplication::translate("slc", ", "));
}

QString itemKindText(ItemKind k)
{
    switch (k) {
    case ItemKind::Install: return QCoreApplication::translate("slc", "Game files");
    case ItemKind::Prefix: return QCoreApplication::translate("slc", "Proton prefix");
    case ItemKind::ShaderCache: return QCoreApplication::translate("slc", "Shader cache");
    case ItemKind::Workshop: return QCoreApplication::translate("slc", "Workshop content");
    case ItemKind::Download: return QCoreApplication::translate("slc", "Unfinished download");
    }
    return {};
}

QString leftoverText(Leftover l)
{
    switch (l) {
    case Leftover::None: return {};
    case Leftover::OtherLibrary: return QCoreApplication::translate("slc", "not in the library where the app is installed; Steam uses the one next to the app.");
    case Leftover::NotInstalled: return QCoreApplication::translate("slc", "the game is not installed in any available library.");
    case Leftover::UnknownShortcut: return QCoreApplication::translate("slc", "no non-Steam shortcut has this ID any more.");
    case Leftover::NoManifest: return QCoreApplication::translate("slc", "no app manifest claims this folder.");
    case Leftover::StaleManifest: return QCoreApplication::translate("slc", "a second copy; Steam's library list points to another one.");
    }
    return {};
}

QString appKindText(AppKind k)
{
    switch (k) {
    case AppKind::Game: return QCoreApplication::translate("slc", "Game");
    case AppKind::Tool: return QCoreApplication::translate("slc", "Tool");
    case AppKind::Shortcut: return QCoreApplication::translate("slc", "Non-Steam");
    case AppKind::SteamInternal: return QCoreApplication::translate("slc", "Steam");
    case AppKind::Unknown: return QCoreApplication::translate("slc", "Unknown");
    }
    return {};
}

QString appStatusText(AppStatus s)
{
    switch (s) {
    case AppStatus::Installed: return QCoreApplication::translate("slc", "Installed");
    case AppStatus::Unverifiable: return QCoreApplication::translate("slc", "On unavailable disk");
    case AppStatus::NotInstalled: return QCoreApplication::translate("slc", "Not installed");
    case AppStatus::Unmanaged: return QCoreApplication::translate("slc", "No manifest");
    }
    return {};
}

QString severityText(Problem::Severity s)
{
    switch (s) {
    case Problem::Info: return QCoreApplication::translate("slc", "Info");
    case Problem::Warning: return QCoreApplication::translate("slc", "Warning");
    case Problem::Error: return QCoreApplication::translate("slc", "Error");
    }
    return {};
}

QString problemKey(const Problem &p)
{
    // The message is translated and may hold sizes that change; it tells problems apart only
    // when nothing else does.
    const QString what = p.appid || !p.path.isEmpty() ? QString() : p.message;
    return QStringList{p.code.isEmpty() ? p.category : p.code, QString::number(p.appid), p.path, what}.join(QLatin1Char('|'));
}

} // namespace slc
