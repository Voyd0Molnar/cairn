// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "sysmetrics.h"

#include "telemetry.h"

#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QDirIterator>
#include <QFileInfo>
#include <QPointF>
#include <QSet>

#include <algorithm>
#include <deque>

#include <dlfcn.h>

namespace slc {

namespace {

QByteArray readSmall(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::Unbuffered | QIODevice::ReadOnly))
        return {};
    return f.read(4096).trimmed();
}

double readNumber(const QString &path, double scale = 1.0)
{
    bool ok = false;
    const double v = readSmall(path).toDouble(&ok);
    return ok ? v * scale : kNoValue;
}

// --- NVML, loaded at run time ---------------------------------------------------------------
using nvmlDevice = void *;
struct NvmlUtil {
    unsigned gpu, memory;
};
struct NvmlMemory {
    unsigned long long total, free, used;
};

struct Nvml {
    void *lib = nullptr;
    bool up = false;
    int (*init)() = nullptr;
    int (*shutdown)() = nullptr;
    int (*byPci)(const char *, nvmlDevice *) = nullptr;
    int (*byIndex)(unsigned, nvmlDevice *) = nullptr;
    int (*name)(nvmlDevice, char *, unsigned) = nullptr;
    int (*util)(nvmlDevice, NvmlUtil *) = nullptr;
    int (*temp)(nvmlDevice, int, unsigned *) = nullptr;
    int (*power)(nvmlDevice, unsigned *) = nullptr;
    int (*clock)(nvmlDevice, int, unsigned *) = nullptr;
    int (*memory)(nvmlDevice, NvmlMemory *) = nullptr;
    int (*fan)(nvmlDevice, unsigned *) = nullptr;

    bool load()
    {
        if (lib)
            return true;
        lib = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!lib)
            return false;
        auto sym = [this](const char *n) { return dlsym(lib, n); };
        init = reinterpret_cast<decltype(init)>(sym("nvmlInit_v2"));
        shutdown = reinterpret_cast<decltype(shutdown)>(sym("nvmlShutdown"));
        byPci = reinterpret_cast<decltype(byPci)>(sym("nvmlDeviceGetHandleByPciBusId_v2"));
        byIndex = reinterpret_cast<decltype(byIndex)>(sym("nvmlDeviceGetHandleByIndex_v2"));
        name = reinterpret_cast<decltype(name)>(sym("nvmlDeviceGetName"));
        util = reinterpret_cast<decltype(util)>(sym("nvmlDeviceGetUtilizationRates"));
        temp = reinterpret_cast<decltype(temp)>(sym("nvmlDeviceGetTemperature"));
        power = reinterpret_cast<decltype(power)>(sym("nvmlDeviceGetPowerUsage"));
        clock = reinterpret_cast<decltype(clock)>(sym("nvmlDeviceGetClockInfo"));
        memory = reinterpret_cast<decltype(memory)>(sym("nvmlDeviceGetMemoryInfo"));
        fan = reinterpret_cast<decltype(fan)>(sym("nvmlDeviceGetFanSpeed"));
        if (!init || !shutdown || !util) {
            dlclose(lib);
            lib = nullptr;
            return false;
        }
        return true;
    }
    ~Nvml()
    {
        if (up)
            shutdown();
        if (lib)
            dlclose(lib);
    }
};

struct Gpu {
    QString device;      // /sys/class/drm/cardN/device
    QString hwmon;       // its hwmon folder, if any
    QString driver;
    QString pci;         // 0000:01:00.0
    QString name;
    bool runtimePm = false;   // power/control == auto: it can sleep
    // NVIDIA
    nvmlDevice handle = nullptr;
    int idle = 0;             // samples in a row at 0 %
    int cooldown = 0;         // samples to wait before taking it again
};

QString pciName(const QString &device, const QString &driver)
{
    // A readable name without pci.ids: the vendor and the driver.
    const QByteArray vendor = readSmall(device + QStringLiteral("/vendor"));
    const QString v = vendor == "0x1002" ? QStringLiteral("AMD") : vendor == "0x10de" ? QStringLiteral("NVIDIA")
        : vendor == "0x8086" ? QStringLiteral("Intel") : QStringLiteral("GPU");
    const bool integrated = readSmall(device + QStringLiteral("/boot_vga")) == "1" && v != QLatin1String("NVIDIA");
    return integrated ? QStringLiteral("%1 %2 (integrated)").arg(v, driver) : QStringLiteral("%1 %2").arg(v, driver);
}

} // namespace

struct SystemSampler::Impl {
    QString sys, proc, frames;
    QList<Gpu> gpus;
    Nvml nvml;
    QVector<quint64> prevBusy, prevTotal;   // [0] all cores, then each core
    QString cpuTemp;
    QStringList cpuFreq;
    // live frames
    QString liveFile;
    qint64 liveOffset = 0;
    QByteArray livePartial;
    std::deque<double> recent;              // last ~30 s of frame times
    double recentSum = 0;
    quint32 liveAppId = 0;
    QString liveProgram;

    void findDevices()
    {
        const QDir drm(sys + QStringLiteral("/class/drm"));
        for (const QString &card : drm.entryList({QStringLiteral("card[0-9]*")}, QDir::Dirs | QDir::System)) {
            if (card.contains(QLatin1Char('-')))
                continue; // connectors: card1-eDP-1
            Gpu g;
            g.device = drm.filePath(card + QStringLiteral("/device"));
            g.driver = QFileInfo(QFileInfo(g.device + QStringLiteral("/driver")).symLinkTarget()).fileName();
            g.pci = QFileInfo(QFileInfo(g.device).canonicalFilePath()).fileName();
            if (g.driver.isEmpty())
                continue;
            const QDir hw(g.device + QStringLiteral("/hwmon"));
            const QStringList h = hw.entryList({QStringLiteral("hwmon*")}, QDir::Dirs | QDir::System);
            if (!h.isEmpty())
                g.hwmon = hw.filePath(h.first());
            g.runtimePm = readSmall(g.device + QStringLiteral("/power/control")) == "auto";
            g.name = pciName(g.device, g.driver);
            gpus.append(g);
        }
        // CPU temperature: k10temp/zenpower (AMD), coretemp (Intel), else a thermal zone.
        const QDir hw(sys + QStringLiteral("/class/hwmon"));
        for (const QString &h : hw.entryList(QDir::Dirs | QDir::System | QDir::NoDotAndDotDot)) {
            const QString n = QString::fromLatin1(readSmall(hw.filePath(h + QStringLiteral("/name"))));
            if (n == QLatin1String("k10temp") || n == QLatin1String("zenpower") || n == QLatin1String("coretemp")
                || n == QLatin1String("cpu_thermal")) {
                cpuTemp = hw.filePath(h + QStringLiteral("/temp1_input"));
                break;
            }
        }
        const QDir cpus(sys + QStringLiteral("/devices/system/cpu"));
        for (const QString &c : cpus.entryList({QStringLiteral("cpu[0-9]*")}, QDir::Dirs | QDir::System)) {
            const QString f = cpus.filePath(c + QStringLiteral("/cpufreq/scaling_cur_freq"));
            if (QFileInfo::exists(f))
                cpuFreq << f;
        }
    }

    bool asleep(const Gpu &g) const
    {
        return g.runtimePm && readSmall(g.device + QStringLiteral("/power/runtime_status")) == "suspended";
    }

    void readCpu(MetricSample &s)
    {
        QFile f(proc + QStringLiteral("/stat"));
        if (f.open(QIODevice::ReadOnly)) {
            QVector<quint64> busy, total;
            // /proc files say they are empty; read them whole, not up to atEnd().
            for (const QByteArray &line : f.readAll().split('\n')) {
                if (!line.startsWith("cpu"))
                    break;
                const QList<QByteArray> v = line.simplified().split(' ');
                quint64 t = 0, idle = 0;
                for (int i = 1; i < v.size() && i <= 8; ++i) {
                    t += v[i].toULongLong();
                    if (i == 4 || i == 5) // idle, iowait
                        idle += v[i].toULongLong();
                }
                busy << t - idle;
                total << t;
            }
            if (prevTotal.size() == total.size() && !total.isEmpty()) {
                auto pct = [&](int i) {
                    const quint64 dt = total[i] - prevTotal[i];
                    return dt ? 100.0 * double(busy[i] - prevBusy[i]) / double(dt) : kNoValue;
                };
                s.cpuUtil = pct(0);
                double mx = 0;
                for (int i = 1; i < total.size(); ++i)
                    if (has(pct(i)))
                        mx = qMax(mx, pct(i));
                s.cpuCoreMax = total.size() > 1 ? mx : kNoValue;
            }
            prevBusy = busy;
            prevTotal = total;
        }
        if (!cpuFreq.isEmpty()) {
            double sum = 0;
            int n = 0;
            for (const QString &p : std::as_const(cpuFreq)) {
                const double v = readNumber(p, 1.0 / 1000.0);
                if (has(v)) {
                    sum += v;
                    ++n;
                }
            }
            if (n)
                s.cpuClockMHz = sum / n;
        }
        if (!cpuTemp.isEmpty())
            s.cpuTempC = readNumber(cpuTemp, 1.0 / 1000.0);
        QFile mi(proc + QStringLiteral("/meminfo"));
        if (mi.open(QIODevice::ReadOnly)) {
            double total = kNoValue, avail = kNoValue;
            for (const QByteArray &line : mi.readAll().split('\n')) {
                if (line.startsWith("MemTotal:"))
                    total = line.mid(9).trimmed().split(' ').value(0).toDouble() / 1024.0;
                else if (line.startsWith("MemAvailable:"))
                    avail = line.mid(13).trimmed().split(' ').value(0).toDouble() / 1024.0;
            }
            s.ramTotalMiB = total;
            if (has(total) && has(avail))
                s.ramUsedMiB = total - avail;
        }
    }

    GpuSample readSysfsGpu(const Gpu &g)
    {
        GpuSample o;
        o.name = g.name;
        o.driver = g.driver;
        if (asleep(g)) { // reading would wake it
            o.asleep = true;
            return o;
        }
        o.util = readNumber(g.device + QStringLiteral("/gpu_busy_percent"));
        const double used = readNumber(g.device + QStringLiteral("/mem_info_vram_used"), 1.0 / 1048576.0);
        const double total = readNumber(g.device + QStringLiteral("/mem_info_vram_total"), 1.0 / 1048576.0);
        o.vramUsedMiB = used;
        o.vramTotalMiB = total;
        if (!g.hwmon.isEmpty()) {
            o.tempC = readNumber(g.hwmon + QStringLiteral("/temp1_input"), 1.0 / 1000.0);
            o.powerW = readNumber(g.hwmon + QStringLiteral("/power1_average"), 1e-6);
            if (!has(o.powerW))
                o.powerW = readNumber(g.hwmon + QStringLiteral("/power1_input"), 1e-6);
            o.clockMHz = readNumber(g.hwmon + QStringLiteral("/freq1_input"), 1e-6);
            o.memClockMHz = readNumber(g.hwmon + QStringLiteral("/freq2_input"), 1e-6);
            o.fanRpm = readNumber(g.hwmon + QStringLiteral("/fan1_input"));
        }
        if (!has(o.clockMHz)) // Intel
            o.clockMHz = readNumber(g.device + QStringLiteral("/drm/") + QFileInfo(g.device).dir().dirName()
                                    + QStringLiteral("/gt_cur_freq_mhz"));
        return o;
    }

    GpuSample readNvidia(Gpu &g)
    {
        GpuSample o;
        o.name = g.name;
        o.driver = g.driver;
        if (g.cooldown > 0)
            --g.cooldown;
        if (!nvml.up) {
            // Taking the card would keep it awake: only when it is awake anyway.
            if (asleep(g) || g.cooldown > 0 || !nvml.load() || nvml.init() != 0) {
                o.asleep = asleep(g);
                return o;
            }
            nvml.up = true;
        }
        if (!g.handle) {
            const QByteArray bus = g.pci.toLatin1();
            if (!nvml.byPci || nvml.byPci(bus.constData(), &g.handle) != 0)
                if (!nvml.byIndex || nvml.byIndex(0, &g.handle) != 0)
                    return o;
            char buf[96] = {};
            if (nvml.name && nvml.name(g.handle, buf, sizeof buf) == 0)
                g.name = o.name = QString::fromLatin1(buf);
        }
        NvmlUtil u{};
        if (nvml.util(g.handle, &u) == 0)
            o.util = u.gpu;
        unsigned v = 0;
        if (nvml.temp && nvml.temp(g.handle, 0, &v) == 0)
            o.tempC = v;
        if (nvml.power && nvml.power(g.handle, &v) == 0)
            o.powerW = v / 1000.0;
        if (nvml.clock && nvml.clock(g.handle, 0, &v) == 0)
            o.clockMHz = v;
        if (nvml.clock && nvml.clock(g.handle, 2, &v) == 0)
            o.memClockMHz = v;
        NvmlMemory m{};
        if (nvml.memory && nvml.memory(g.handle, &m) == 0) {
            o.vramUsedMiB = double(m.used) / 1048576.0;
            o.vramTotalMiB = double(m.total) / 1048576.0;
        }
        if (nvml.fan && nvml.fan(g.handle, &v) == 0)
            o.fanPercent = v;
        // Idle on a laptop: let go, so the card can sleep again.
        g.idle = has(o.util) && o.util < 1 ? g.idle + 1 : 0;
        if (g.runtimePm && g.idle >= 10) {
            nvml.shutdown();
            nvml.up = false;
            for (Gpu &other : gpus)
                other.handle = nullptr;
            g.idle = 0;
            g.cooldown = 30;
        }
        return o;
    }

    QString newestLive() const
    {
        QString best;
        QDateTime bestTime;
        QDirIterator it(frames, {QStringLiteral("*.csv")}, QDir::Files);
        while (it.hasNext()) {
            it.next();
            const QDateTime m = it.fileInfo().lastModified();
            if (!bestTime.isValid() || m > bestTime) {
                bestTime = m;
                best = it.filePath();
            }
        }
        // The layer flushes every second; a log untouched for longer has ended.
        if (best.isEmpty() || bestTime.msecsTo(QDateTime::currentDateTime()) > 4000)
            return {};
        return best;
    }

    void readLive(MetricSample &s)
    {
        const QString file = frames.isEmpty() ? QString() : newestLive();
        if (file != liveFile) {
            liveFile = file;
            liveOffset = 0;
            livePartial.clear();
            recent.clear();
            recentSum = 0;
            liveAppId = 0;
            liveProgram.clear();
        }
        if (liveFile.isEmpty())
            return;
        QFile f(liveFile);
        if (!f.open(QIODevice::ReadOnly))
            return;
        f.seek(liveOffset);
        const QByteArray chunk = livePartial + f.readAll();
        liveOffset = f.pos();
        const qsizetype cut = chunk.lastIndexOf('\n');
        livePartial = chunk.mid(cut + 1);
        std::vector<double> fresh;
        for (const QByteArray &line : chunk.left(qMax<qsizetype>(0, cut)).split('\n')) {
            if (line.startsWith("# appid="))
                liveAppId = line.mid(8).trimmed().toUInt();
            else if (line.startsWith("# program="))
                liveProgram = QString::fromUtf8(line.mid(10).trimmed());
            bool ok = false;
            const double ms = line.toDouble(&ok);
            if (ok && ms > 0)
                fresh.push_back(ms);
        }
        for (double ms : fresh) {
            recent.push_back(ms);
            recentSum += ms;
        }
        while (recentSum > 30000.0 && recent.size() > 1) {
            recentSum -= recent.front();
            recent.pop_front();
        }
        s.liveFrameLog = liveFile;
        s.liveAppId = liveAppId;
        s.liveProgram = liveProgram;
        if (recent.empty())
            return;
        // The last second of frames.
        double t = 0, worst = 0;
        int n = 0;
        for (auto it = recent.rbegin(); it != recent.rend() && t < 1000.0; ++it, ++n) {
            t += *it;
            worst = qMax(worst, *it);
        }
        s.fps = 1000.0 * n / t;
        s.frameMs = t / n;
        s.frameMsMax = worst;
        std::vector<double> sorted(recent.begin(), recent.end());
        const size_t k = qMax<size_t>(1, sorted.size() / 100);
        std::partial_sort(sorted.begin(), sorted.begin() + qsizetype(k), sorted.end(), std::greater<double>());
        double slow = 0;
        for (size_t i = 0; i < k; ++i)
            slow += sorted[i];
        s.low1Fps = 1000.0 / (slow / double(k));
    }
};

SystemSampler::SystemSampler(const QString &frameFolder, const QString &sysRoot, const QString &procRoot)
    : d(std::make_unique<Impl>())
{
    d->sys = sysRoot;
    d->proc = procRoot;
    d->frames = frameFolder;
    d->findDevices();
}

SystemSampler::~SystemSampler() = default;

MetricSample SystemSampler::sample()
{
    MetricSample s;
    s.when = QDateTime::currentDateTime();
    d->readCpu(s);
    for (Gpu &g : d->gpus)
        s.gpus << (g.driver == QLatin1String("nvidia") ? d->readNvidia(g) : d->readSysfsGpu(g));
    d->readLive(s);
    return s;
}

QStringList SystemSampler::gpuNames() const
{
    QStringList out;
    for (const Gpu &g : d->gpus)
        out << g.name;
    return out;
}

QString SystemSampler::liveFrameLog() const { return d->frames.isEmpty() ? QString() : d->newestLive(); }

// --- logs -----------------------------------------------------------------------------------

QString metricsLogFolder() { return QFileInfo(frameLogFolder()).path() + QStringLiteral("/metrics"); }

QString metricsLogFor(const QString &frameLog)
{
    const QString p = metricsLogFolder() + QLatin1Char('/') + QFileInfo(frameLog).completeBaseName() + QStringLiteral(".metrics.csv");
    return QFileInfo::exists(p) ? p : QString();
}

namespace {

QString num(double v, int prec = 1) { return has(v) ? QString::number(v, 'f', prec) : QString(); }

const QStringList kGpuColumns{QStringLiteral("util"), QStringLiteral("mhz"), QStringLiteral("mem_mhz"), QStringLiteral("vram_mib"),
                              QStringLiteral("vram_total_mib"), QStringLiteral("temp"), QStringLiteral("power_w"),
                              QStringLiteral("fan_rpm"), QStringLiteral("fan_pct")};

} // namespace

MetricsRecorder::~MetricsRecorder() { stop(); }

bool MetricsRecorder::start(const QString &path, const MetricSample &first, const QString &frameLog, QString *error,
                            const RunningGame *game)
{
    stop();
    QDir().mkpath(QFileInfo(path).path());
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = m_file.errorString();
        return false;
    }
    m_started = first.when.isValid() ? first.when : QDateTime::currentDateTime();
    m_gpus = int(first.gpus.size());
    QByteArray head = "# cairn-metrics 1\n# started=" + m_started.toString(Qt::ISODate).toUtf8() + '\n';
    if (!frameLog.isEmpty())
        head += "# frames=" + QFileInfo(frameLog).fileName().toUtf8() + '\n';
    if (game) {
        head += "# appid=" + QByteArray::number(game->appid) + '\n';
        if (!game->program.isEmpty())
            head += "# program=" + game->program.toUtf8() + '\n';
        if (!game->tool.isEmpty())
            head += "# tool=" + game->tool.toUtf8() + '\n';
        if (!game->name.isEmpty())
            head += "# game=" + game->name.toUtf8() + '\n';
    }
    for (int i = 0; i < m_gpus; ++i)
        head += "# gpu" + QByteArray::number(i) + '=' + first.gpus[i].name.toUtf8() + '\n';
    QStringList cols{QStringLiteral("t_s"), QStringLiteral("cpu_util"), QStringLiteral("cpu_core_max"), QStringLiteral("cpu_mhz"),
                     QStringLiteral("cpu_temp"), QStringLiteral("ram_used_mib"), QStringLiteral("fps"), QStringLiteral("frame_ms"),
                     QStringLiteral("frame_ms_max")};
    for (int i = 0; i < m_gpus; ++i)
        for (const QString &c : kGpuColumns)
            cols << QStringLiteral("gpu%1_%2").arg(i).arg(c);
    head += cols.join(QLatin1Char(',')).toUtf8() + '\n';
    m_file.write(head);
    append(first);
    return true;
}

void MetricsRecorder::append(const MetricSample &s)
{
    if (!m_file.isOpen())
        return;
    QStringList v{QString::number(m_started.msecsTo(s.when) / 1000.0, 'f', 2), num(s.cpuUtil), num(s.cpuCoreMax), num(s.cpuClockMHz, 0),
                  num(s.cpuTempC), num(s.ramUsedMiB, 0), num(s.fps), num(s.frameMs, 2), num(s.frameMsMax, 2)};
    for (int i = 0; i < m_gpus; ++i) {
        const GpuSample g = i < s.gpus.size() ? s.gpus[i] : GpuSample{};
        v << num(g.util) << num(g.clockMHz, 0) << num(g.memClockMHz, 0) << num(g.vramUsedMiB, 0) << num(g.vramTotalMiB, 0)
          << num(g.tempC) << num(g.powerW) << num(g.fanRpm, 0) << num(g.fanPercent, 0);
    }
    m_file.write(v.join(QLatin1Char(',')).toUtf8() + '\n');
    m_file.flush();
}

void MetricsRecorder::stop()
{
    if (m_file.isOpen())
        m_file.close();
}

namespace {

// Steam's own helpers and Wine's services carry the game's AppID too; they are not the game.
bool helperProgram(const QString &name)
{
    static const QSet<QString> helpers{
        QStringLiteral("steam"), QStringLiteral("reaper"), QStringLiteral("pressure-vessel-wrap"), QStringLiteral("pv-bwrap"),
        QStringLiteral("srt-bwrap"), QStringLiteral("bwrap"), QStringLiteral("steam-runtime-launcher-service"),
        QStringLiteral("steam-runtime-launch-client"), QStringLiteral("pressure-vessel-adverb"), QStringLiteral("wineserver"),
        QStringLiteral("wine"), QStringLiteral("wine64"), QStringLiteral("wine-preloader"), QStringLiteral("wine64-preloader"),
        QStringLiteral("python3"), QStringLiteral("python"), QStringLiteral("sh"), QStringLiteral("bash"), QStringLiteral("proton"),
        QStringLiteral("steamwebhelper"), QStringLiteral("gameoverlayui"), QStringLiteral("gamescope"), QStringLiteral("mangohud"),
        QStringLiteral("winedevice.exe"), QStringLiteral("services.exe"), QStringLiteral("explorer.exe"), QStringLiteral("plugplay.exe"),
        QStringLiteral("svchost.exe"), QStringLiteral("rpcss.exe"), QStringLiteral("tabtip.exe"), QStringLiteral("conhost.exe"),
        QStringLiteral("start.exe"), QStringLiteral("steam.exe"), QStringLiteral("winemenubuilder.exe"), QStringLiteral("rundll32.exe"),
        QStringLiteral("cmd.exe"), QStringLiteral("crashpad_handler"), QStringLiteral("crashpad_handler.exe"),
        QStringLiteral("unitycrashhandler64.exe"), QStringLiteral("unitycrashhandler32.exe"), QStringLiteral("easyanticheat.exe"),
        QStringLiteral("easyanticheat_eos.exe"), QStringLiteral("iscriptevaluator.exe"), QStringLiteral("xalia.exe"),
        QStringLiteral("steamerrorreporter.exe"), QStringLiteral("steamerrorreporter64.exe"), QStringLiteral("cat"),
        QStringLiteral("lsass.exe"), QStringLiteral("wineboot.exe"), QStringLiteral("winedbg.exe"), QStringLiteral("msiexec.exe"),
        QStringLiteral("regsvr32.exe"), QStringLiteral("ngen.exe"), QStringLiteral("mscorsvw.exe"), QStringLiteral("iexplore.exe"),
        QStringLiteral("dxsetup.exe"), QStringLiteral("dotnetfx.exe"), QStringLiteral("crashreportclient.exe"),
        QStringLiteral("sleep"), QStringLiteral("timeout"), QStringLiteral("env"), QStringLiteral("gamemoderun")};
    const QString n = name.toLower();
    if (helpers.contains(n))
        return true;
    // The Steam Runtime's own pieces (pressure-vessel, its library capsule tools) and Wine's.
    static const QStringList prefixes{QStringLiteral("i386-linux-gnu-"), QStringLiteral("x86_64-linux-gnu-"),
                                      QStringLiteral("aarch64-linux-gnu-"), QStringLiteral("pressure-vessel"),
                                      QStringLiteral("steam-runtime"), QStringLiteral("srt-"), QStringLiteral("pv-"),
                                      QStringLiteral("ld-linux"), QStringLiteral("wine"), QStringLiteral("steam-launch"),
                                      QStringLiteral("steamwebhelper"), QStringLiteral("proton")};
    for (const QString &p : prefixes)
        if (n.startsWith(p))
            return true;
    return n.contains(QLatin1String("capsule"));
}

QString baseOf(QString p)
{
    p.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return p.mid(p.lastIndexOf(QLatin1Char('/')) + 1);
}

QString safeName(QString s)
{
    for (QChar &c : s)
        if (!(c.isLetterOrNumber() || c == QLatin1Char('.') || c == QLatin1Char('-')))
            c = QLatin1Char('_');
    return s.left(60);
}

} // namespace

QString toolFromPaths(const QString &paths)
{
    for (QString part : paths.split(QLatin1Char(':'), Qt::SkipEmptyParts)) {
        while (part.endsWith(QLatin1Char('/')))
            part.chop(1);
        const QString base = part.mid(part.lastIndexOf(QLatin1Char('/')) + 1);
        if (!base.isEmpty() && !base.contains(QLatin1String("steamlinuxruntime"), Qt::CaseInsensitive))
            return base;
    }
    return QStringLiteral("native");
}

QList<RunningGame> runningSteamGames(const QString &procRoot)
{
    struct Best {
        QString program;
        QString tool;
        int score = -1;
    };
    QHash<quint32, Best> found;
    const QDir proc(procRoot);
    for (const QString &pidText : proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool ok = false;
        pidText.toInt(&ok);
        if (!ok)
            continue;
        QFile env(proc.filePath(pidText + QStringLiteral("/environ")));
        if (!env.open(QIODevice::ReadOnly))
            continue; // other users' processes
        quint64 appid = 0, gameId = 0;
        QString toolPaths;
        bool hasToolPaths = false;
        for (const QByteArray &kv : env.readAll().split('\0')) {
            if (kv.startsWith("SteamAppId="))
                appid = kv.mid(11).toULongLong();
            else if (kv.startsWith("SteamGameId="))
                gameId = kv.mid(12).toULongLong();
            else if (kv.startsWith("STEAM_COMPAT_TOOL_PATHS=")) {
                toolPaths = QString::fromLocal8Bit(kv.mid(24));
                hasToolPaths = true;
            }
        }
        if (!appid && gameId) // a non-Steam shortcut: its 32-bit ID is in the top half
            appid = gameId > 0xffffffffull ? gameId >> 32 : gameId;
        if (!appid || appid > 0xffffffffull)
            continue;
        QFile cmd(proc.filePath(pidText + QStringLiteral("/cmdline")));
        QString argv0Path;
        if (cmd.open(QIODevice::ReadOnly))
            argv0Path = QString::fromUtf8(cmd.read(4096).split('\0').value(0));
        const QString argv0 = baseOf(argv0Path);
        const QString exe = QFileInfo(proc.filePath(pidText + QStringLiteral("/exe"))).symLinkTarget();
        QString program = argv0.isEmpty() ? baseOf(exe) : argv0;
        // Wine shows Windows programs by their Windows path (Z:\…\steamapps\common\Game\game.exe).
        QString where = argv0Path.toLower();
        where.replace(QLatin1Char('\\'), QLatin1Char('/'));
        // 3: the game's own folder; 2: some other .exe; 1: some other program; 0: a helper.
        int score = 1;
        if (helperProgram(program) || program.isEmpty()
            || where.contains(QLatin1String("/windows/system32/")) || where.contains(QLatin1String("/windows/syswow64/")))
            score = 0; // Steam's and Proton's helpers, and Windows' own programs under Wine (lsass.exe, services.exe, …)
        else if (where.contains(QLatin1String("/steamapps/common/")) || exe.contains(QLatin1String("/steamapps/common/")))
            score = 3;
        else if (program.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive))
            score = 2;
        Best &b = found[quint32(appid)];
        if (score > b.score) {
            b.score = score;
            b.program = score ? program : QString();
            b.tool = hasToolPaths ? toolFromPaths(toolPaths) : QStringLiteral("native");
        }
    }
    QList<RunningGame> out;
    for (auto it = found.constBegin(); it != found.constEnd(); ++it) {
        RunningGame g;
        g.appid = it.key();
        g.key = QStringLiteral("steam-") + QString::number(it.key());
        g.program = it->program;
        g.tool = it->tool;
        g.sure = it->score >= 2;
        out << g;
    }
    return out;
}

RunningGame gameOfFrameLog(const MetricSample &s)
{
    RunningGame g;
    // A log whose header is not written yet says nothing about whose it is: wait for it.
    if (s.liveFrameLog.isEmpty() || (!s.liveAppId && s.liveProgram.isEmpty()))
        return g;
    g.appid = s.liveAppId;
    g.program = s.liveProgram;
    g.key = s.liveAppId ? QStringLiteral("steam-") + QString::number(s.liveAppId) : QStringLiteral("frames-") + s.liveProgram;
    g.sure = true; // the frame layer runs inside the game itself
    return g;
}

void GameMonitor::feed(const MetricSample &s, const QList<RunningGame> &running)
{
    QSet<QString> now;
    for (const RunningGame &g : running) {
        if (g.key.isEmpty())
            continue;
        now.insert(g.key);
        auto it = m_logs.find(g.key);
        if (it == m_logs.end()) {
            // At its first moments a game shows only Steam's and Proton's helpers: give its own
            // program up to 30 s to appear, so the log is named after the game, not a helper.
            if (!g.sure) {
                const QDateTime first = m_waiting.value(g.key);
                if (!first.isValid()) {
                    m_waiting.insert(g.key, s.when);
                    continue;
                }
                if (first.secsTo(s.when) < 30)
                    continue;
            }
            m_waiting.remove(g.key);
            const QString who = g.appid ? QString::number(g.appid) : safeName(g.name.isEmpty() ? g.key : g.name);
            const QString path = metricsLogFolder() + QLatin1Char('/') + who + QLatin1Char('_')
                + safeName(g.program.isEmpty() ? QStringLiteral("game") : g.program) + QLatin1Char('_')
                + s.when.toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")) + QStringLiteral(".metrics.csv");
            Log l{g, std::make_shared<MetricsRecorder>()};
            if (l.rec->start(path, s, {}, nullptr, &g))
                m_logs.insert(g.key, l);
            continue;
        }
        it->rec->append(s);
    }
    for (auto it = m_waiting.begin(); it != m_waiting.end();)
        it = now.contains(it.key()) ? std::next(it) : m_waiting.erase(it);
    for (auto it = m_logs.begin(); it != m_logs.end();)
        if (!now.contains(it.key())) {
            it->rec->stop();
            it = m_logs.erase(it);
        } else {
            ++it;
        }
}

QStringList GameMonitor::recordingNames() const
{
    QStringList out;
    for (const Log &l : m_logs)
        out << (!l.game.name.isEmpty() ? l.game.name
                : !l.game.program.isEmpty() ? QStringLiteral("AppID %1 (%2)").arg(l.game.appid).arg(l.game.program)
                                            : QStringLiteral("AppID %1").arg(l.game.appid));
    return out;
}

void GameMonitor::stopAll()
{
    for (Log &l : m_logs)
        l.rec->stop();
    m_logs.clear();
    m_waiting.clear();
}

MetricsLog readMetricsLog(const QString &path)
{
    MetricsLog log;
    log.file = path;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        log.error = f.errorString();
        return log;
    }
    QStringList cols;
    bool ours = false;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (line.isEmpty())
            continue;
        if (line.startsWith('#')) {
            if (line.startsWith("# cairn-metrics"))
                ours = true;
            else if (line.startsWith("# started="))
                log.started = QDateTime::fromString(QString::fromLatin1(line.mid(10)), Qt::ISODate);
            else if (line.startsWith("# frames="))
                log.frameLog = QString::fromUtf8(line.mid(9));
            else if (line.startsWith("# gpu"))
                log.gpuNames << QString::fromUtf8(line.mid(line.indexOf('=') + 1));
            else if (line.startsWith("# appid="))
                log.appid = line.mid(8).toUInt();
            else if (line.startsWith("# program="))
                log.program = QString::fromUtf8(line.mid(10));
            else if (line.startsWith("# tool="))
                log.tool = QString::fromUtf8(line.mid(7));
            else if (line.startsWith("# game="))
                log.gameName = QString::fromUtf8(line.mid(7));
            continue;
        }
        const QList<QByteArray> v = line.split(',');
        if (cols.isEmpty()) {
            for (const QByteArray &c : v)
                cols << QString::fromLatin1(c);
            continue;
        }
        bool ok = false;
        const double t = v.value(0).toDouble(&ok);
        if (!ok)
            continue;
        log.t << t;
        for (int i = 1; i < cols.size(); ++i) {
            bool okv = false;
            const double x = v.value(i).toDouble(&okv);
            log.columns[cols[i]] << (okv ? x : kNoValue);
        }
    }
    if (!ours || cols.isEmpty())
        log.error = QStringLiteral("not a CAIRN metrics log");
    return log;
}

QVector<QPointF> MetricsLog::series(const QString &column) const
{
    QVector<QPointF> out;
    const QVector<double> v = columns.value(column);
    for (int i = 0; i < t.size() && i < v.size(); ++i)
        if (has(v[i]))
            out << QPointF(t[i], v[i]);
    return out;
}

namespace {

struct MetricsHead {
    QString file;
    QDateTime started;
    QString frames;
    quint32 appid = 0;
    QString program;
    QString tool;
    double seconds = 0;
    bool used = false;
};

// The header lines and the last row's time, without reading the whole file.
MetricsHead readHead(const QString &path)
{
    MetricsHead h;
    h.file = path;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return h;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (!line.startsWith('#'))
            break;
        if (line.startsWith("# started="))
            h.started = QDateTime::fromString(QString::fromLatin1(line.mid(10)), Qt::ISODate);
        else if (line.startsWith("# frames="))
            h.frames = QString::fromUtf8(line.mid(9));
        else if (line.startsWith("# appid="))
            h.appid = line.mid(8).toUInt();
        else if (line.startsWith("# program="))
            h.program = QString::fromUtf8(line.mid(10));
        else if (line.startsWith("# tool="))
            h.tool = QString::fromUtf8(line.mid(7));
    }
    f.seek(qMax<qint64>(0, f.size() - 4096));
    const QList<QByteArray> tail = f.readAll().trimmed().split('\n');
    if (!tail.isEmpty())
        h.seconds = tail.last().split(',').value(0).toDouble();
    return h;
}

} // namespace

QList<Session> readGameSessions(const QString &frameFolder, const QString &metricsFolder, double minSeconds)
{
    QList<Session> out = readFrameLogs(frameFolder, minSeconds);
    QList<MetricsHead> heads;
    QDirIterator it(metricsFolder, {QStringLiteral("*.csv")}, QDir::Files);
    while (it.hasNext()) {
        const QString f = it.next();
        if (!it.fileName().startsWith(QLatin1String("manual_")))
            heads << readHead(f);
    }
    // Each frame log gets the metrics of the same game recorded at the same time.
    for (Session &s : out) {
        if (!s.error.isEmpty())
            continue;
        const QString name = QFileInfo(s.file).fileName();
        for (MetricsHead &h : heads) {
            if (h.used)
                continue;
            const bool named = h.frames == name;
            const bool sameGame = (s.appid && h.appid == s.appid) || (!s.appid && !h.program.isEmpty() && h.program == s.program);
            const bool overlaps = h.started.isValid() && s.started.isValid() && h.started.addSecs(-10) <= s.started.addSecs(qint64(s.seconds))
                && h.started.addSecs(qint64(h.seconds) + 10) >= s.started;
            if (named || (sameGame && overlaps)) {
                s.metricsFile = h.file;
                if (s.tool.isEmpty())
                    s.tool = h.tool;
                h.used = true;
                break;
            }
        }
    }
    // Games CAIRN saw run without their frames.
    for (const MetricsHead &h : std::as_const(heads)) {
        if (h.used || !h.frames.isEmpty() || h.seconds < minSeconds || !h.started.isValid())
            continue;
        Session s;
        s.file.clear();
        s.metricsFile = h.file;
        s.hasFrames = false;
        s.appid = h.appid;
        s.program = h.program;
        s.tool = h.tool;
        s.started = h.started;
        s.seconds = h.seconds;
        out << s;
    }
    std::sort(out.begin(), out.end(), [](const Session &a, const Session &b) { return a.started > b.started; });
    return out;
}

QList<RecordingFile> recordingFiles(const QString &frameFolder, const QString &metricsFolder)
{
    QList<RecordingFile> out;
    for (const QString &folder : {frameFolder, metricsFolder}) {
        const QDir d(folder);
        for (const QFileInfo &fi : d.entryInfoList({QStringLiteral("*.csv")}, QDir::Files)) {
            RecordingFile f;
            f.path = fi.absoluteFilePath();
            f.modified = fi.lastModified();
            f.size = fi.size();
            f.manual = fi.fileName().startsWith(QLatin1String("manual_"));
            // <appid>_<program>_<time>…: the AppID leads the name of a game's logs.
            bool ok = false;
            const quint32 id = fi.fileName().section(QLatin1Char('_'), 0, 0).toUInt(&ok);
            f.appid = ok && !f.manual ? id : 0;
            out << f;
        }
    }
    std::sort(out.begin(), out.end(), [](const RecordingFile &a, const RecordingFile &b) { return a.modified > b.modified; });
    return out;
}

int deleteRecordings(const QStringList &paths, const QString &frameFolder, const QString &metricsFolder, qint64 *freed,
                     QStringList *failed)
{
    const QString frames = QDir(frameFolder).canonicalPath(), metrics = QDir(metricsFolder).canonicalPath();
    int gone = 0;
    qint64 bytes = 0;
    for (const QString &p : paths) {
        const QFileInfo fi(p);
        // Only CAIRN's own recordings: a .csv directly in one of its two folders, not a link.
        const QString dir = QFileInfo(fi.absolutePath()).canonicalFilePath();
        const bool ours = fi.isFile() && !fi.isSymLink() && fi.suffix() == QLatin1String("csv")
            && !dir.isEmpty() && (dir == frames || dir == metrics);
        if (!ours) {
            if (failed && QFileInfo::exists(p))
                *failed << p;
            continue;
        }
        const qint64 size = fi.size();
        if (QFile::remove(p)) {
            ++gone;
            bytes += size;
        } else if (failed) {
            *failed << p;
        }
    }
    if (freed)
        *freed = bytes;
    return gone;
}

int recordingKeepDays()
{
    return qMax(0, QSettings().value(QStringLiteral("telemetry/keepDays"), 0).toInt());
}

void setRecordingKeepDays(int days) { QSettings().setValue(QStringLiteral("telemetry/keepDays"), qMax(0, days)); }

int pruneRecordings(const QString &frameFolder, const QString &metricsFolder, int days, const QDateTime &now, qint64 *freed)
{
    if (freed)
        *freed = 0;
    if (days <= 0)
        return 0;
    const QDateTime cut = now.addDays(-days);
    QStringList old;
    for (const RecordingFile &f : recordingFiles(frameFolder, metricsFolder))
        if (!f.manual && f.modified < cut)
            old << f.path;
    return old.isEmpty() ? 0 : deleteRecordings(old, frameFolder, metricsFolder, freed);
}

namespace {

double median(QVector<double> v)
{
    if (v.isEmpty())
        return 0;
    std::sort(v.begin(), v.end());
    const qsizetype n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

} // namespace

std::optional<Slowdown> slowdownOf(const QList<Session> &sessions, quint32 appid)
{
    QList<Session> runs;
    for (const Session &s : sessions)
        if (s.appid == appid && appid && s.hasFrames && s.error.isEmpty() && s.seconds >= 120 && s.stats.avgFps > 0)
            runs << s;
    std::sort(runs.begin(), runs.end(), [](const Session &a, const Session &b) { return a.started > b.started; });
    if (runs.size() < 3)
        return std::nullopt;
    const Session &last = runs.first();
    const QList<Session> base = runs.mid(1, 5);
    QVector<double> fps, lows;
    QHash<QString, int> tools;
    QStringList toolOrder; // newest first: a tie goes to the one used last
    for (const Session &s : base) {
        fps << s.stats.avgFps;
        if (s.stats.low1Fps > 0)
            lows << s.stats.low1Fps;
        if (!s.tool.isEmpty()) {
            if (!tools.contains(s.tool))
                toolOrder << s.tool;
            ++tools[s.tool];
        }
    }
    Slowdown d;
    d.appid = appid;
    d.run = last;
    d.baseRuns = int(base.size());
    d.baseFps = median(fps);
    d.baseLow = lows.size() >= 2 ? median(lows) : 0;
    d.fpsChange = d.baseFps > 0 ? last.stats.avgFps / d.baseFps - 1 : 0;
    d.lowChange = d.baseLow > 0 && last.stats.low1Fps > 0 ? last.stats.low1Fps / d.baseLow - 1 : 0;
    int most = 0;
    for (const QString &t : std::as_const(toolOrder))
        if (tools.value(t) > most) {
            most = tools.value(t);
            d.toolBefore = t;
        }
    if (d.fpsChange <= -0.15 || d.lowChange <= -0.25)
        return d;
    return std::nullopt;
}

QList<Slowdown> slowdowns(const QList<Session> &sessions)
{
    QList<Slowdown> out;
    QSet<quint32> seen;
    for (const Session &s : sessions)
        if (s.appid && !seen.contains(s.appid)) {
            seen.insert(s.appid);
            if (const auto d = slowdownOf(sessions, s.appid))
                out << *d;
        }
    std::sort(out.begin(), out.end(), [](const Slowdown &a, const Slowdown &b) { return a.run.started > b.run.started; });
    return out;
}

QString slowdownText(const Slowdown &d)
{
    auto pct = [](double c) { return QStringLiteral("%1%2 %").arg(c < 0 ? QStringLiteral("−") : QStringLiteral("+")).arg(qRound(qAbs(c) * 100)); };
    QStringList parts;
    parts << QCoreApplication::translate("slc", "average %1 FPS, %2 in the %n run(s) before (%3)", nullptr, d.baseRuns)
                 .arg(QString::number(d.run.stats.avgFps, 'f', 0), QString::number(d.baseFps, 'f', 0), pct(d.fpsChange));
    if (d.baseLow > 0 && d.run.stats.low1Fps > 0)
        parts << QCoreApplication::translate("slc", "1% low %1, was %2 (%3)")
                     .arg(QString::number(d.run.stats.low1Fps, 'f', 0), QString::number(d.baseLow, 'f', 0), pct(d.lowChange));
    QString text = parts.join(QStringLiteral("; ")) + QLatin1Char('.');
    if (!d.toolBefore.isEmpty() && !d.run.tool.isEmpty() && d.toolBefore != d.run.tool)
        text += QLatin1Char(' ') + QCoreApplication::translate("slc", "It ran with %1, before with %2.").arg(d.run.tool, d.toolBefore);
    return text;
}

} // namespace slc

