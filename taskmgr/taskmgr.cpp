// taskmgr -- Windows Task-Manager (Windows 2000) für ice2k
//
// Registerkarten wie im Original:
//   Anwendungen    -- Fenster mit Taskleistenschaltfläche (_NET_CLIENT_LIST)
//   Prozesse       -- /proc, Spalten wie im Original (Spalten auswählen...)
//   Systemleistung -- CPU- und Speicheranzeige mit Verlauf, Insgesamt,
//                     Physikalischer/Zugesicherter/Kernel-Speicher
// Dazu die Statusleiste (Prozesse, CPU-Auslastung, Zugesicherter Speicher)
// und das CPU-Symbol im Infobereich der Taskleiste.
//
// Aufruf: Strg+Alt+Entf -> "Task-Manager", Rechtsklick auf die Taskleiste
// -> "Task-Manager", Strg+Umschalt+Esc. Läuft schon ein Task-Manager, wird
// dieser nach vorne geholt statt einen zweiten zu starten.
//
// Fremde Prozesse beenden, Priorität erhöhen oder Zugehörigkeit ändern geht
// nur mit Root-Rechten: dann fragt i2ksudo (einmal pro Sitzung des
// Task-Managers, danach gilt der sudo-Zeitstempel).

#include <fx.h>
#include <fxkeys.h>
#include <FXPNGIcon.h>

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XRes.h>

#include <sys/types.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sched.h>
#include <signal.h>
#include <dirent.h>
#include <unistd.h>
#include <pwd.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <time.h>

#include <map>
#include <set>
#include <deque>
#include <vector>
#include <string>
#include <algorithm>

#include <ice2k/comctl32.h>
#include <ice2k/i2ktray/I2KTrayApp.h>
#include <ice2k/i2ktray/I2KTrayIcon.h>

#include "res/foxres.h"

// ---------------------------------------------------------------------------
// Sprache nach LC_ALL / LC_MESSAGES / LANG (de* = Deutsch, sonst Englisch)
// ---------------------------------------------------------------------------
static int detectGerman() {
	const char* v = getenv("LC_ALL");
	if (!v || !*v) v = getenv("LC_MESSAGES");
	if (!v || !*v) v = getenv("LANG");
	return v && strncmp(v, "de", 2) == 0;
}
static const int german = detectGerman();
#define TR(en, de) (german ? (de) : (en))

// ---------------------------------------------------------------------------
// Hilfen
// ---------------------------------------------------------------------------
static Display* dpy = NULL;
static Window rootw = 0;
static long clkTck = 100;
static long pageKB = 4;
static int ncpu = 1;

static FXString fmt(const char* f, ...) {
	char buf[1024];
	va_list ap;
	va_start(ap, f);
	vsnprintf(buf, sizeof(buf), f, ap);
	va_end(ap);
	return FXString(buf);
}

// 12345678 -> "12.345.678" (deutsch) bzw. "12,345,678"
static FXString thousands(unsigned long long v) {
	char raw[32];
	snprintf(raw, sizeof(raw), "%llu", v);
	std::string s(raw), out;
	int n = (int)s.size();
	for (int i = 0; i < n; i++) {
		out += s[i];
		int rest = n - i - 1;
		if (rest > 0 && rest % 3 == 0) out += german ? '.' : ',';
	}
	return FXString(out.c_str());
}

static bool readFile(const char* path, std::string& out) {
	FILE* f = fopen(path, "r");
	if (!f) return false;
	char buf[4096];
	size_t n;
	out.clear();
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
	fclose(f);
	return true;
}

static unsigned long long meminfoKB(const std::string& mi, const char* key) {
	size_t p = mi.find(key);
	if (p == std::string::npos) return 0;
	p += strlen(key);
	return strtoull(mi.c_str() + p, NULL, 10);
}

static Atom A(const char* name) { return XInternAtom(dpy, name, False); }

// Eine Fenstereigenschaft lesen (XFree durch den Aufrufer)
static unsigned char* getProp(Window w, Atom prop, Atom type, unsigned long* n) {
	Atom rtype; int rfmt; unsigned long nitems = 0, after = 0;
	unsigned char* data = NULL;
	if (XGetWindowProperty(dpy, w, prop, 0, 0x7fffffff, False, type, &rtype, &rfmt,
	                       &nitems, &after, &data) != Success || !data) {
		if (n) *n = 0;
		return NULL;
	}
	if (n) *n = nitems;
	return data;
}

static void sendWmMessage(Window w, Atom type, long d0, long d1 = 0, long d2 = 0, long d3 = 0, long d4 = 0) {
	XEvent e;
	memset(&e, 0, sizeof(e));
	e.xclient.type = ClientMessage;
	e.xclient.window = w;
	e.xclient.message_type = type;
	e.xclient.format = 32;
	e.xclient.data.l[0] = d0;
	e.xclient.data.l[1] = d1;
	e.xclient.data.l[2] = d2;
	e.xclient.data.l[3] = d3;
	e.xclient.data.l[4] = d4;
	XSendEvent(dpy, rootw, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
	XFlush(dpy);
}

static bool windowExists(Window w) {
	unsigned long n = 0;
	unsigned char* d = getProp(rootw, A("_NET_CLIENT_LIST"), XA_WINDOW, &n);
	bool found = false;
	if (d) {
		Window* list = (Window*)d;
		for (unsigned long i = 0; i < n; i++) if (list[i] == w) { found = true; break; }
		XFree(d);
	}
	return found;
}

static FXString latin1ToUtf8(const char* s) {
	std::string out;
	for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
		if (*p < 0x80) out += (char)*p;
		else { out += (char)(0xC0 | (*p >> 6)); out += (char)(0x80 | (*p & 0x3F)); }
	}
	return FXString(out.c_str());
}

static FXString windowTitle(Window w) {
	unsigned long n = 0;
	unsigned char* d = getProp(w, A("_NET_WM_NAME"), A("UTF8_STRING"), &n);
	if (d && n) {
		FXString t((const char*)d, (FXint)n);
		XFree(d);
		return t;
	}
	if (d) XFree(d);
	char* name = NULL;
	if (XFetchName(dpy, w, &name) && name) {
		FXString t = latin1ToUtf8(name);
		XFree(name);
		return t;
	}
	return FXString();
}

static int windowPid(Window w) {
	unsigned long n = 0;
	unsigned char* d = getProp(w, A("_NET_WM_PID"), XA_CARDINAL, &n);
	int pid = 0;
	if (d && n) pid = (int)((unsigned long*)d)[0];
	if (d) XFree(d);
	if (pid > 0) return pid;
	// Ältere Programme (xcalc ...) setzen kein _NET_WM_PID: den X-Server
	// fragen (X-Resource-Erweiterung)
	int ev, er;
	if (!XResQueryExtension(dpy, &ev, &er)) return 0;
	XResClientIdSpec spec;
	spec.client = w;
	spec.mask = XRES_CLIENT_ID_PID_MASK;
	long nids = 0;
	XResClientIdValue* ids = NULL;
	if (XResQueryClientIds(dpy, 1, &spec, &nids, &ids) == Success) {
		for (long i = 0; i < nids; i++) {
			if (XResGetClientIdType(&ids[i]) == XRES_CLIENT_ID_PID) { pid = (int)XResGetClientPid(&ids[i]); break; }
		}
		XResClientIdsDestroy(nids, ids);
	}
	return pid > 0 ? pid : 0;
}

static bool hasAtom(Window w, const char* prop, const char* value) {
	unsigned long n = 0;
	unsigned char* d = getProp(w, A(prop), XA_ATOM, &n);
	bool r = false;
	if (d) {
		Atom want = A(value);
		for (unsigned long i = 0; i < n; i++) if (((Atom*)d)[i] == want) r = true;
		XFree(d);
	}
	return r;
}

// Gehört das Fenster in die Liste "Anwendungen" (= hat es eine
// Taskleistenschaltfläche)?
static bool isTaskWindow(Window w) {
	if (hasAtom(w, "_NET_WM_STATE", "_NET_WM_STATE_SKIP_TASKBAR")) return false;
	unsigned long n = 0;
	unsigned char* d = getProp(w, A("_NET_WM_WINDOW_TYPE"), XA_ATOM, &n);
	bool ok = true;
	if (d) {
		Atom normal = A("_NET_WM_WINDOW_TYPE_NORMAL"), dialog = A("_NET_WM_WINDOW_TYPE_DIALOG");
		ok = false;
		for (unsigned long i = 0; i < n; i++) {
			Atom t = ((Atom*)d)[i];
			if (t == normal || t == dialog) { ok = true; break; }
		}
		XFree(d);
	}
	return ok;
}

// Ersatz: Symbol aus WM_HINTS (icon_pixmap/icon_mask), wie es ältere
// X-Programme (xcalc, xclock ...) setzen
static FXIcon* hintsIcon(FXApp* app, Window w, int size) {
	XWMHints* h = XGetWMHints(dpy, w);
	if (!h) return NULL;
	Pixmap pm = (h->flags & IconPixmapHint) ? h->icon_pixmap : None;
	Pixmap mk = (h->flags & IconMaskHint) ? h->icon_mask : None;
	XFree(h);
	if (pm == None) return NULL;
	Window r; int x, y; unsigned int pw, ph, bw, depth;
	if (!XGetGeometry(dpy, pm, &r, &x, &y, &pw, &ph, &bw, &depth) || !pw || !ph) return NULL;
	XImage* img = XGetImage(dpy, pm, 0, 0, pw, ph, AllPlanes, ZPixmap);
	if (!img) return NULL;
	XImage* mimg = mk != None ? XGetImage(dpy, mk, 0, 0, pw, ph, 1, XYPixmap) : NULL;
	FXIcon* ic = new FXIcon(app, NULL, 0, IMAGE_OWNED | IMAGE_KEEP, size, size);
	for (int yy = 0; yy < size; yy++) {
		for (int xx = 0; xx < size; xx++) {
			int sx = xx * (int)pw / size, sy = yy * (int)ph / size;
			unsigned long p = XGetPixel(img, sx, sy);
			if (mimg && !XGetPixel(mimg, sx, sy)) { ic->setPixel(xx, yy, FXRGBA(255, 255, 255, 0)); continue; }
			FXColor c;
			if (depth == 1) c = p ? FXRGBA(0, 0, 0, 255) : FXRGBA(255, 255, 255, 255);
			else c = FXRGBA((p >> 16) & 0xff, (p >> 8) & 0xff, p & 0xff, 255);
			ic->setPixel(xx, yy, c);
		}
	}
	XDestroyImage(img);
	if (mimg) XDestroyImage(mimg);
	ic->create();
	return ic;
}

// Standardsymbol für Fenster ohne eigenes Symbol: kleines Fenster mit
// blauer Titelleiste
static FXIcon* defaultIcon(FXApp* app, int size) {
	FXIcon* ic = new FXIcon(app, NULL, 0, IMAGE_OWNED | IMAGE_KEEP, size, size);
	int m = size / 8, tb = size / 4;
	for (int y = 0; y < size; y++) {
		for (int x = 0; x < size; x++) {
			FXColor c = FXRGBA(255, 255, 255, 0);
			if (x >= m && x < size - m && y >= m + 1 && y < size - m) {
				bool border = x == m || x == size - m - 1 || y == m + 1 || y == size - m - 1;
				if (border) c = FXRGBA(0, 0, 0, 255);
				else if (y < m + 1 + tb) c = FXRGBA(0, 0, 128, 255);
				else c = FXRGBA(255, 255, 255, 255);
			}
			ic->setPixel(x, y, c);
		}
	}
	ic->create();
	return ic;
}

// Fenstersymbol aus _NET_WM_ICON in der Größe "size"
static FXIcon* windowIcon(FXApp* app, Window w, int size) {
	unsigned long n = 0;
	unsigned char* d = getProp(w, A("_NET_WM_ICON"), XA_CARDINAL, &n);
	if (!d) {
		FXIcon* hi = hintsIcon(app, w, size);
		return hi ? hi : defaultIcon(app, size);
	}
	unsigned long* p = (unsigned long*)d;
	unsigned long best = (unsigned long)-1, bw = 0, bh = 0, i = 0;
	while (i + 2 < n) {
		unsigned long iw = p[i], ih = p[i + 1];
		if (iw == 0 || ih == 0 || i + 2 + iw * ih > n) break;
		// kleinstes Symbol >= size, sonst das größte
		bool better = false;
		if (best == (unsigned long)-1) better = true;
		else if (bw < (unsigned long)size) better = iw > bw;
		else better = iw >= (unsigned long)size && iw < bw;
		if (better) { best = i; bw = iw; bh = ih; }
		i += 2 + iw * ih;
	}
	if (best == (unsigned long)-1) { XFree(d); return defaultIcon(app, size); }
	FXIcon* ic = new FXIcon(app, NULL, 0, IMAGE_OWNED | IMAGE_KEEP, size, size);
	for (int y = 0; y < size; y++) {
		for (int x = 0; x < size; x++) {
			unsigned long sx = (unsigned long)x * bw / size, sy = (unsigned long)y * bh / size;
			unsigned long argb = p[best + 2 + sy * bw + sx];
			unsigned a = (argb >> 24) & 0xff, r = (argb >> 16) & 0xff, g = (argb >> 8) & 0xff, b = argb & 0xff;
			if (a < 96) { ic->setPixel(x, y, FXRGBA(255, 255, 255, 0)); continue; }
			// halbtransparente Kanten gegen Weiß mischen
			r = (r * a + 255 * (255 - a)) / 255;
			g = (g * a + 255 * (255 - a)) / 255;
			b = (b * a + 255 * (255 - a)) / 255;
			ic->setPixel(x, y, FXRGBA(r, g, b, 255));
		}
	}
	XFree(d);
	ic->create();
	return ic;
}

// Ein Programm direkt (ohne Shell) starten und auf das Ende warten.
// Für i2ksudo wichtig: der Task-Manager ist dann der Elternprozess von
// sudo, der sudo-Zeitstempel gilt für alle weiteren Aufrufe.
static int runWait(const std::vector<std::string>& args) {
	pid_t pid = fork();
	if (pid < 0) return -1;
	if (pid == 0) {
		std::vector<char*> av;
		for (size_t i = 0; i < args.size(); i++) av.push_back((char*)args[i].c_str());
		av.push_back(NULL);
		execvp(av[0], &av[0]);
		_exit(127);
	}
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// Programm im Hintergrund starten (doppelt geforkt: kein Zombie)
static void runDetached(const char* cmd) {
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			setsid();
			execlp("sh", "sh", "-c", cmd, (char*)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0) while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

// ---------------------------------------------------------------------------
// Prozessdaten
// ---------------------------------------------------------------------------
enum {
	COL_NAME, COL_PID, COL_CPU, COL_CPUTIME, COL_MEM, COL_PEAKMEM, COL_DELTAMEM,
	COL_FAULTS, COL_DELTAFAULTS, COL_VM, COL_PRIO, COL_HANDLES, COL_THREADS,
	COL_USER, COL_SESSION, COL_IOREAD, COL_IOWRITE, COL_IOREADB, COL_IOWRITEB,
	COL_COUNT
};

struct ColumnDef {
	const char* en; const char* de;          // Spaltenkopf
	const char* chooseEn; const char* chooseDe; // Text in "Spalten auswählen"
	int width;
	bool defaultOn;
};

static const ColumnDef columns[COL_COUNT] = {
	{ "Image Name", "Name", "Image Name", "Abbildname", 104, true },
	{ "PID", "PID", "PID (Process Identifier)", "PID (Prozess-ID)", 40, true },
	{ "CPU", "CPU", "CPU Usage", "CPU-Nutzung", 36, true },
	{ "CPU Time", "CPU-Zeit", "CPU Time", "CPU-Zeit", 64, true },
	{ "Mem Usage", "Speichernutzung", "Memory Usage", "Speichernutzung", 96, true },
	{ "Peak Mem Usage", "Max. Speichernutzung", "Peak Memory Usage", "Maximale Speichernutzung", 120, false },
	{ "Mem Delta", "Speicheränderung", "Memory Usage Delta", "Änderung der Speichernutzung", 100, false },
	{ "Page Faults", "Seitenfehler", "Page Faults", "Seitenfehler", 80, false },
	{ "PF Delta", "SF-Änderung", "Page Faults Delta", "Änderung der Seitenfehler", 80, false },
	{ "VM Size", "VM-Größe", "Virtual Memory Size", "Virtuelle Speichergröße", 80, false },
	{ "Base Pri", "Basispriorität", "Base Priority", "Basispriorität", 100, false },
	{ "Handles", "Handles", "Handle Count", "Handleanzahl", 56, false },
	{ "Threads", "Threads", "Thread Count", "Threadanzahl", 56, false },
	{ "User Name", "Benutzername", "User Name", "Benutzername", 90, false },
	{ "Session ID", "Sitzungs-ID", "Session ID", "Sitzungs-ID", 70, false },
	{ "I/O Reads", "E/A-Lesen", "I/O Reads", "E/A-Lesevorgänge", 70, false },
	{ "I/O Writes", "E/A-Schreiben", "I/O Writes", "E/A-Schreibvorgänge", 80, false },
	{ "I/O Read Bytes", "E/A-Lesen (Bytes)", "I/O Read Bytes", "E/A-Lesevorgänge (Bytes)", 110, false },
	{ "I/O Write Bytes", "E/A-Schreiben (Bytes)", "I/O Write Bytes", "E/A-Schreibvorgänge (Bytes)", 120, false },
};

struct Proc {
	int pid, ppid;
	FXString name, user;
	unsigned long long ticks, prevTicks;
	int cpu;
	long long memKB, prevMemKB, peakKB, vmKB;
	long long faults, prevFaults;
	int threads, nice, handles, policy;
	unsigned long session;
	long long ioR, ioW, ioRB, ioWB;
	bool hasIo, seen, fresh;
	Proc() : pid(0), ppid(0), ticks(0), prevTicks(0), cpu(0), memKB(0), prevMemKB(0), peakKB(0), vmKB(0),
	         faults(0), prevFaults(0), threads(0), nice(0), handles(-1), policy(0), session(0),
	         ioR(0), ioW(0), ioRB(0), ioWB(0), hasIo(false), seen(false), fresh(true) {}
};

struct CpuTimes {
	unsigned long long user, nice, sys, idle, iowait, irq, softirq, steal;
	CpuTimes() : user(0), nice(0), sys(0), idle(0), iowait(0), irq(0), softirq(0), steal(0) {}
	unsigned long long total() const { return user + nice + sys + idle + iowait + irq + softirq + steal; }
	unsigned long long idleAll() const { return idle + iowait; }
	unsigned long long kernel() const { return sys + irq + softirq; }
};

static std::map<int, Proc> procs;        // Schlüssel: PID (0 = Leerlaufprozess, 2 = System)
static int sortCol = -1;                 // -1 = unsortiert
static bool sortDesc = false;
static std::map<uid_t, FXString> userCache;

static FXString userName(uid_t uid) {
	std::map<uid_t, FXString>::iterator it = userCache.find(uid);
	if (it != userCache.end()) return it->second;
	struct passwd* pw = getpwuid(uid);
	FXString n = pw ? FXString(pw->pw_name) : fmt("%u", (unsigned)uid);
	userCache[uid] = n;
	return n;
}

static void readCpuTimes(std::vector<CpuTimes>& out) {
	out.clear();
	std::string s;
	if (!readFile("/proc/stat", s)) return;
	size_t pos = 0;
	while (pos < s.size()) {
		size_t e = s.find('\n', pos);
		if (e == std::string::npos) e = s.size();
		std::string line = s.substr(pos, e - pos);
		pos = e + 1;
		if (line.compare(0, 3, "cpu") != 0) continue;
		CpuTimes t;
		const char* p = line.c_str() + 3;
		while (*p && *p != ' ') p++;
		sscanf(p, "%llu %llu %llu %llu %llu %llu %llu %llu", &t.user, &t.nice, &t.sys, &t.idle,
		       &t.iowait, &t.irq, &t.softirq, &t.steal);
		out.push_back(t);
	}
}

static std::string baseName(const std::string& s) {
	size_t p = s.rfind('/');
	return p == std::string::npos ? s : s.substr(p + 1);
}

// Prozessname wie im Task-Manager: comm, bei abgeschnittenem comm (15
// Zeichen) der volle Programmname aus der Befehlszeile.
static FXString procName(const std::string& comm, const std::string& cmdline) {
	if (comm.size() >= 15 && !cmdline.empty()) {
		std::string b = baseName(std::string(cmdline.c_str()));
		if (b.compare(0, comm.size(), comm) == 0) return FXString(b.c_str());
	}
	return FXString(comm.c_str());
}

// Alle Prozesse einlesen; totalDelta = verstrichene Jiffies aller CPUs
static void sampleProcs(unsigned long long totalDelta, const CpuTimes& cpuAll, unsigned long long& threadsSum) {
	for (std::map<int, Proc>::iterator it = procs.begin(); it != procs.end(); ++it) it->second.seen = false;

	threadsSum = 0;
	Proc sysAgg;
	unsigned long long sysTicks = 0;
	int sysThreads = 0;

	DIR* dir = opendir("/proc");
	if (!dir) return;
	struct dirent* de;
	char path[256];
	std::string stat, status, cmdline, io;
	while ((de = readdir(dir))) {
		if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
		int pid = atoi(de->d_name);
		snprintf(path, sizeof(path), "/proc/%d/stat", pid);
		if (!readFile(path, stat)) continue;
		size_t lp = stat.find('('), rp = stat.rfind(')');
		if (lp == std::string::npos || rp == std::string::npos) continue;
		std::string comm = stat.substr(lp + 1, rp - lp - 1);
		// Felder ab Nr. 3 (state)
		std::vector<std::string> f;
		{
			const char* p = stat.c_str() + rp + 2;
			while (*p) {
				while (*p == ' ') p++;
				const char* q = p;
				while (*q && *q != ' ' && *q != '\n') q++;
				if (q > p) f.push_back(std::string(p, q - p));
				if (!*q || *q == '\n') break;
				p = q;
			}
		}
		if (f.size() < 22) continue;
		int ppid = atoi(f[1].c_str());
		unsigned long long ticks = strtoull(f[11].c_str(), NULL, 10) + strtoull(f[12].c_str(), NULL, 10);
		int threads = atoi(f[17].c_str());
		threadsSum += threads;

		// Kernel-Threads -> Zeile "System"
		bool kthread = (pid == 2 || ppid == 2);
		if (kthread) {
			sysTicks += ticks;
			sysThreads += threads;
			continue;
		}

		Proc& pr = procs[pid];
		bool isNew = pr.pid == 0;
		pr.pid = pid;
		pr.ppid = ppid;
		pr.seen = true;
		pr.prevTicks = isNew ? ticks : pr.ticks;
		pr.ticks = ticks;
		pr.prevMemKB = isNew ? -1 : pr.memKB;
		pr.prevFaults = isNew ? -1 : pr.faults;
		pr.faults = strtoll(f[7].c_str(), NULL, 10) + strtoll(f[9].c_str(), NULL, 10);
		pr.nice = atoi(f[16].c_str());
		pr.threads = threads;
		pr.vmKB = strtoll(f[20].c_str(), NULL, 10) / 1024;
		pr.memKB = strtoll(f[21].c_str(), NULL, 10) * pageKB;
		pr.policy = f.size() > 38 ? atoi(f[38].c_str()) : 0;
		pr.cpu = totalDelta ? (int)((pr.ticks - pr.prevTicks) * 100 / totalDelta) : 0;
		if (pr.cpu > 99) pr.cpu = 99;

		if (isNew) {
			snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
			readFile(path, cmdline);
			pr.name = procName(comm, cmdline);
			snprintf(path, sizeof(path), "/proc/%d/status", pid);
			if (readFile(path, status)) {
				size_t u = status.find("\nUid:");
				if (u != std::string::npos) pr.user = userName((uid_t)strtoul(status.c_str() + u + 5, NULL, 10));
			}
			snprintf(path, sizeof(path), "/proc/%d/sessionid", pid);
			std::string sid;
			if (readFile(path, sid)) {
				unsigned long v = strtoul(sid.c_str(), NULL, 10);
				pr.session = v == 4294967295UL ? 0 : v;
			}
		} else if (pr.name.empty()) {
			pr.name = FXString(comm.c_str());
		}

		snprintf(path, sizeof(path), "/proc/%d/status", pid);
		if (readFile(path, status)) {
			size_t h = status.find("\nVmHWM:");
			pr.peakKB = h != std::string::npos ? strtoll(status.c_str() + h + 7, NULL, 10) : pr.memKB;
		}

		// Handles = offene Dateideskriptoren (bei fremden Prozessen ohne Recht)
		snprintf(path, sizeof(path), "/proc/%d/fd", pid);
		DIR* fd = opendir(path);
		if (fd) {
			int c = 0;
			struct dirent* e2;
			while ((e2 = readdir(fd))) if (e2->d_name[0] != '.') c++;
			closedir(fd);
			pr.handles = c;
		} else {
			pr.handles = -1;
		}

		snprintf(path, sizeof(path), "/proc/%d/io", pid);
		pr.hasIo = readFile(path, io);
		if (pr.hasIo) {
			pr.ioR = meminfoKB(io, "syscr:");
			pr.ioW = meminfoKB(io, "syscw:");
			pr.ioRB = meminfoKB(io, "read_bytes:");
			pr.ioWB = meminfoKB(io, "write_bytes:");
		}
	}
	closedir(dir);

	// System (alle Kernel-Threads)
	Proc& sp = procs[2];
	bool spNew = sp.pid == 0;
	sp.pid = 2;
	sp.seen = true;
	sp.name = "System";
	sp.user = "SYSTEM";
	sp.prevTicks = spNew ? sysTicks : sp.ticks;
	sp.ticks = sysTicks;
	sp.cpu = totalDelta && sp.ticks >= sp.prevTicks ? (int)((sp.ticks - sp.prevTicks) * 100 / totalDelta) : 0;
	if (sp.cpu > 99) sp.cpu = 99;
	sp.threads = sysThreads;
	sp.prevMemKB = spNew ? -1 : sp.memKB;
	sp.memKB = 0;
	sp.peakKB = 0;
	sp.handles = -1;

	// Leerlaufprozess
	Proc& ip = procs[0];
	bool ipNew = ip.name.empty();
	ip.pid = 0;
	ip.seen = true;
	ip.name = TR("System Idle Process", "Leerlaufprozess");
	ip.user = "SYSTEM";
	ip.prevTicks = ipNew ? cpuAll.idleAll() : ip.ticks;
	ip.ticks = cpuAll.idleAll();
	ip.cpu = totalDelta ? (int)((ip.ticks - ip.prevTicks) * 100 / totalDelta) : 0;
	if (ip.cpu > 99) ip.cpu = 99;
	ip.threads = ncpu;
	ip.prevMemKB = ipNew ? -1 : 16;
	ip.memKB = 16;
	ip.peakKB = 16;
	ip.handles = 0;

	for (std::map<int, Proc>::iterator it = procs.begin(); it != procs.end();) {
		if (!it->second.seen) procs.erase(it++);
		else ++it;
	}
}

static FXString cpuTime(unsigned long long ticks) {
	unsigned long long s = ticks / (unsigned long long)clkTck;
	return fmt("%llu:%02llu:%02llu", s / 3600, (s / 60) % 60, s % 60);
}

static FXString prioName(const Proc& p) {
	if (p.policy == SCHED_FIFO || p.policy == SCHED_RR || p.nice <= -20) return TR("Realtime", "Echtzeit");
	if (p.nice <= -10) return TR("High", "Hoch");
	if (p.nice < 0) return TR("AboveNormal", "Höher als normal");
	if (p.nice == 0) return TR("Normal", "Normal");
	if (p.nice < 10) return TR("BelowNormal", "Niedriger als normal");
	return TR("Low", "Niedrig");
}

static FXString cellText(const Proc& p, int col) {
	switch (col) {
	case COL_NAME: return p.name;
	case COL_PID: return fmt("%d", p.pid);
	case COL_CPU: return fmt("%02d", p.cpu);
	case COL_CPUTIME: return cpuTime(p.ticks);
	case COL_MEM: return thousands(p.memKB) + " K";
	case COL_PEAKMEM: return thousands(p.peakKB) + " K";
	case COL_DELTAMEM: {
		long long d = p.prevMemKB < 0 ? 0 : p.memKB - p.prevMemKB;
		return (d < 0 ? FXString("-") : FXString("")) + thousands(d < 0 ? -d : d) + " K";
	}
	case COL_FAULTS: return thousands(p.faults);
	case COL_DELTAFAULTS: return thousands(p.prevFaults < 0 ? 0 : p.faults - p.prevFaults);
	case COL_VM: return thousands(p.vmKB) + " K";
	case COL_PRIO: return p.pid <= 2 ? FXString(TR("N/A", "--")) : prioName(p);
	case COL_HANDLES: return p.handles < 0 ? FXString("") : thousands(p.handles);
	case COL_THREADS: return fmt("%d", p.threads);
	case COL_USER: return p.user;
	case COL_SESSION: return fmt("%lu", p.session);
	case COL_IOREAD: return p.hasIo ? thousands(p.ioR) : FXString("");
	case COL_IOWRITE: return p.hasIo ? thousands(p.ioW) : FXString("");
	case COL_IOREADB: return p.hasIo ? thousands(p.ioRB) : FXString("");
	case COL_IOWRITEB: return p.hasIo ? thousands(p.ioWB) : FXString("");
	}
	return FXString();
}

static long long sortKey(const Proc& p, int col) {
	switch (col) {
	case COL_PID: return p.pid;
	case COL_CPU: return p.cpu;
	case COL_CPUTIME: return (long long)p.ticks;
	case COL_MEM: return p.memKB;
	case COL_PEAKMEM: return p.peakKB;
	case COL_DELTAMEM: return p.prevMemKB < 0 ? 0 : p.memKB - p.prevMemKB;
	case COL_FAULTS: return p.faults;
	case COL_DELTAFAULTS: return p.prevFaults < 0 ? 0 : p.faults - p.prevFaults;
	case COL_VM: return p.vmKB;
	case COL_PRIO: return -p.nice;
	case COL_HANDLES: return p.handles;
	case COL_THREADS: return p.threads;
	case COL_SESSION: return (long long)p.session;
	case COL_IOREAD: return p.ioR;
	case COL_IOWRITE: return p.ioW;
	case COL_IOREADB: return p.ioRB;
	case COL_IOWRITEB: return p.ioWB;
	}
	return 0;
}

static FXint procSortFunc(const FXIconItem* a, const FXIconItem* b) {
	int pa = (int)(FXival)a->getData(), pb = (int)(FXival)b->getData();
	std::map<int, Proc>::const_iterator ia = procs.find(pa), ib = procs.find(pb);
	if (ia == procs.end() || ib == procs.end()) return 0;
	const Proc& x = ia->second;
	const Proc& y = ib->second;
	int r = 0;
	if (sortCol == COL_NAME || sortCol == COL_USER) {
		r = comparecase(sortCol == COL_NAME ? x.name : x.user, sortCol == COL_NAME ? y.name : y.user);
	} else {
		long long kx = sortKey(x, sortCol), ky = sortKey(y, sortCol);
		r = kx < ky ? -1 : kx > ky ? 1 : 0;
	}
	if (r == 0) r = x.pid < y.pid ? -1 : x.pid > y.pid ? 1 : 0;
	return sortDesc ? -r : r;
}

// ---------------------------------------------------------------------------
// Liste mit anklickbaren Spaltenköpfen
// ---------------------------------------------------------------------------
class TMList : public FXIconList {
	FXDECLARE(TMList)
protected:
	TMList() {}
public:
	enum { ID_HEADERCLICK = 9000 };
	TMList(FXComposite* p, FXObject* tgt, FXSelector sel, FXuint opts)
		: FXIconList(p, tgt, sel, opts, 0, 0, 0, 0) {}
	long onHeaderClick(FXObject*, FXSelector, void* ptr) {
		if (target) target->tryHandle(this, FXSEL(SEL_COMMAND, ID_HEADERCLICK), ptr);
		return 1;
	}
};

FXDEFMAP(TMList) TMListMap[] = {
	FXMAPFUNC(SEL_COMMAND, FXIconList::ID_HEADER_CHANGE, TMList::onHeaderClick),
};
FXIMPLEMENT(TMList, FXIconList, TMListMap, ARRAYNUMBER(TMListMap))

// ---------------------------------------------------------------------------
// Anzeige "CPU-Nutzung" / "MEM-Nutzung" (LED-Balken) und Verlaufsdiagramm
// ---------------------------------------------------------------------------
class Meter : public FXFrame {
	FXDECLARE(Meter)
protected:
	Meter() {}
public:
	double value, kvalue;
	bool showKernel;
	FXString text;
	Meter(FXComposite* p)
		: FXFrame(p, FRAME_NONE | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0),
		  value(0), kvalue(0), showKernel(false) {
		backColor = FXRGB(0, 0, 0);
	}
	virtual FXint getDefaultWidth() { return 60; }
	virtual FXint getDefaultHeight() { return 70; }
	long onPaint(FXObject*, FXSelector, void* ptr) {
		FXEvent* ev = (FXEvent*)ptr;
		FXDCWindow dc(this, ev);
		dc.setForeground(FXRGB(0, 0, 0));
		dc.fillRectangle(0, 0, width, height);
		FXFont* font = getApp()->getNormalFont();
		dc.setFont(font);
		int th = font->getFontHeight();
		int barTop = 6, barBottom = height - th - 8;
		int barW = 33;
		int bx = (width - barW) / 2;
		int half = (barW - 1) / 2;
		int segs = (barBottom - barTop) / 3;
		if (segs < 1) segs = 1;
		int lit = (int)(value * segs + 0.5);
		int klit = showKernel ? (int)(kvalue * segs + 0.5) : 0;
		for (int i = 0; i < segs; i++) {
			int y = barBottom - i * 3 - 2;
			FXColor c = FXRGB(0, 128, 64);
			if (i < lit) c = i < klit ? FXRGB(255, 0, 0) : FXRGB(0, 255, 0);
			dc.setForeground(c);
			if (i < lit) {
				dc.fillRectangle(bx, y, half, 2);
				dc.fillRectangle(bx + half + 1, y, half, 2);
			} else {
				// unbeleuchtete Segmente punktiert
				for (int x = bx; x < bx + barW; x += 2) dc.fillRectangle(x, y, 1, 1);
			}
		}
		dc.setForeground(FXRGB(0, 255, 0));
		int tw = font->getTextWidth(text);
		dc.drawText((width - tw) / 2, height - 5 - font->getFontDescent(), text);
		return 1;
	}
};
FXDEFMAP(Meter) MeterMap[] = { FXMAPFUNC(SEL_PAINT, 0, Meter::onPaint) };
FXIMPLEMENT(Meter, FXFrame, MeterMap, ARRAYNUMBER(MeterMap))

typedef std::deque<double> History;
static const size_t HISTORY_MAX = 600;
static int gridShift = 0;    // Gitter wandert mit jeder Aktualisierung

class Graph : public FXFrame {
	FXDECLARE(Graph)
protected:
	Graph() {}
public:
	const History* main;
	const History* kernel;
	FXColor color;
	Graph(FXComposite* p, FXColor c)
		: FXFrame(p, FRAME_NONE | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0),
		  main(NULL), kernel(NULL), color(c) {
		backColor = FXRGB(0, 0, 0);
	}
	virtual FXint getDefaultWidth() { return 60; }
	virtual FXint getDefaultHeight() { return 70; }
	void plot(FXDCWindow& dc, const History* h, FXColor c) {
		if (!h || h->size() < 2) return;
		dc.setForeground(c);
		const int step = 2;
		int x = width - 1;
		for (size_t i = h->size() - 1; i > 0 && x - step >= 0; i--, x -= step) {
			int y1 = height - 1 - (int)((*h)[i] * (height - 2));
			int y0 = height - 1 - (int)((*h)[i - 1] * (height - 2));
			dc.drawLine(x - step, y0, x, y1);
		}
	}
	long onPaint(FXObject*, FXSelector, void* ptr) {
		FXEvent* ev = (FXEvent*)ptr;
		FXDCWindow dc(this, ev);
		dc.setForeground(FXRGB(0, 0, 0));
		dc.fillRectangle(0, 0, width, height);
		dc.setForeground(FXRGB(0, 128, 64));
		const int g = 12;
		for (int y = height - 1; y >= 0; y -= g) dc.drawLine(0, y, width, y);
		for (int x = width - 1 - (gridShift % g); x >= 0; x -= g) dc.drawLine(x, 0, x, height);
		plot(dc, kernel, FXRGB(255, 0, 0));
		plot(dc, main, color);
		return 1;
	}
};
FXDEFMAP(Graph) GraphMap[] = { FXMAPFUNC(SEL_PAINT, 0, Graph::onPaint) };
FXIMPLEMENT(Graph, FXFrame, GraphMap, ARRAYNUMBER(GraphMap))

// ---------------------------------------------------------------------------
// Meldungen mit deutschen Knöpfen
// ---------------------------------------------------------------------------
static FXIcon* warnIcon = NULL;
static FXIcon* errIcon = NULL;

static bool askBox(FXWindow* owner, const FXString& title, const FXString& text, FXIcon* icon,
                   const FXString& yes, const FXString& no) {
	FXDialogBox dlg(owner, title, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0, 0, 0, 0, 12, 12, 12, 12, 0, 0);
	FXVerticalFrame* main = new FXVerticalFrame(&dlg, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0, 0, 14);
	FXHorizontalFrame* body = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0);
	if (icon) new FXLabel(body, "", icon, LAYOUT_TOP);
	new FXLabel(body, text, NULL, JUSTIFY_LEFT | LAYOUT_TOP);
	FXHorizontalFrame* btns = new FXHorizontalFrame(main, LAYOUT_CENTER_X | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0);
	new I2KButton(btns, yes, NULL, &dlg, FXDialogBox::ID_ACCEPT,
	              BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0, 0, 0, 0, 16, 16, 3, 3);
	if (!no.empty())
		new I2KButton(btns, no, NULL, &dlg, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | BUTTON_DEFAULT, 0, 0, 0, 0, 16, 16, 3, 3);
	return dlg.execute(PLACEMENT_OWNER) != 0;
}

static void errorBox(FXWindow* owner, const FXString& title, const FXString& text) {
	askBox(owner, title, text, errIcon, "OK", "");
}

// ---------------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------------
struct AppWin {
	Window w;
	FXString title;
	int pid;
	FXIcon* mini;
	FXIcon* big;
	bool seen;
};

class TaskMgr : public FXMainWindow {
	FXDECLARE(TaskMgr)
protected:
	TaskMgr() {}

	FXMenuBar* menubar;
	FXMenuPane *fileMenu, *optMenu, *viewMenu, *speedMenu, *cpuHistMenu, *winMenu, *helpMenu;
	FXMenuTitle* winTitle;
	FXMenuCheck *chkOnTop, *chkMinOnUse, *chkHideMin, *chkKernel;
	FXMenuRadio *radHigh, *radNormal, *radLow, *radPause, *radBig, *radSmall, *radDetails, *radCpuOne, *radCpuEach;
	FXMenuSeparator* viewSep;
	FXMenuCommand* cmdSelCols;
	FXMenuCascade* cascCpuHist;

	FXTabBook* tabs;
	TMList* appList;
	TMList* procList;

	Meter* cpuMeter;
	Meter* memMeter;
	FXHorizontalFrame* cpuGraphs;
	Graph* cpuGraphAll;
	std::vector<Graph*> cpuGraphEach;
	Graph* memGraph;
	FXLabel *lHandles, *lThreads, *lProcs, *lCommitTotal, *lCommitLimit, *lCommitPeak,
	        *lPhysTotal, *lPhysAvail, *lPhysCache, *lKernTotal, *lKernPaged, *lKernNonpaged;
	FXLabel *sbProcs, *sbCpu, *sbMem;

	I2KTrayIcon* tray;
	FXIcon* trayIcons[2];
	int trayToggle;
	FXIcon* icon16;
	FXIcon* icon32;

	std::map<Window, AppWin> apps;
	std::vector<Window> appOrder;
	std::map<Window, FXlong> pendingClose;

	std::vector<int> visibleCols;
	std::vector<CpuTimes> lastCpu;
	History cpuHist, cpuKernHist, memHist;
	std::vector<History> cpuEachHist, cpuEachKernHist;
	unsigned long long commitPeak;

	int speed;            // ms, 0 = angehalten
	bool onTop, minOnUse, hideMin, kernelTimes, cpuEach;
	int appView;          // 0 groß, 1 klein, 2 Details
	bool sudoAsked;
	FXlong shownAt;

public:
	enum {
		ID_TIMER = FXMainWindow::ID_LAST, ID_MINCHECK, ID_CLOSECHECK,
		ID_TABS, ID_NEWTASK, ID_QUIT, ID_ONTOP, ID_MINONUSE, ID_HIDEMIN,
		ID_REFRESH, ID_SPEED_HIGH, ID_SPEED_NORMAL, ID_SPEED_LOW, ID_SPEED_PAUSE,
		ID_VIEW_BIG, ID_VIEW_SMALL, ID_VIEW_DETAILS, ID_SELCOLS,
		ID_CPU_ONE, ID_CPU_EACH, ID_KERNEL, ID_ABOUT,
		ID_APPLIST, ID_ENDTASK, ID_SWITCHTO, ID_BRINGFRONT, ID_MINIMIZE, ID_MAXIMIZE,
		ID_CASCADE, ID_TILEH, ID_TILEV, ID_GOTOPROC,
		ID_PROCLIST, ID_ENDPROC, ID_ENDTREE,
		ID_PRIO_RT, ID_PRIO_HIGH, ID_PRIO_ABOVE, ID_PRIO_NORMAL, ID_PRIO_BELOW, ID_PRIO_LOW,
		ID_AFFINITY, ID_TRAY, ID_RESTORE,
		ID_LAST
	};

	TaskMgr(FXApp* app);
	virtual void create();
	virtual ~TaskMgr();

	void buildMenus();
	FXVerticalFrame* buildAppsTab(FXComposite* p);
	FXVerticalFrame* buildProcsTab(FXComposite* p);
	FXVerticalFrame* buildPerfTab(FXComposite* p);
	FXLabel* valueRow(FXMatrix* m, const char* en, const char* de);

	void loadSettings();
	void saveSettings();
	void applyColumns();
	void updateMenus();
	void setOnTop(bool on);
	void startTimer();

	void refresh();
	void refreshApps();
	void refreshProcs();
	void refreshPerf(unsigned long long threadsSum);
	void updateTray(int cpuPercent);

	std::vector<Window> selectedApps();
	int selectedPid();
	void selectPid(int pid);
	bool endProcess(int pid, bool tree);
	bool killPid(int pid);
	bool privileged(const std::vector<std::string>& args);
	void arrangeWindows(int mode);
	void showUnderTray();

	long onTimer(FXObject*, FXSelector, void*);
	long onMinCheck(FXObject*, FXSelector, void*);
	long onCloseCheck(FXObject*, FXSelector, void*);
	long onTabs(FXObject*, FXSelector, void*);
	long onCmdNewTask(FXObject*, FXSelector, void*);
	long onCmdQuit(FXObject*, FXSelector, void*);
	long onCmdOption(FXObject*, FXSelector, void*);
	long onCmdRefresh(FXObject*, FXSelector, void*);
	long onCmdSpeed(FXObject*, FXSelector, void*);
	long onCmdAppView(FXObject*, FXSelector, void*);
	long onCmdSelCols(FXObject*, FXSelector, void*);
	long onCmdCpuHist(FXObject*, FXSelector, void*);
	long onCmdAbout(FXObject*, FXSelector, void*);
	long onAppListRight(FXObject*, FXSelector, void*);
	long onAppListDbl(FXObject*, FXSelector, void*);
	long onCmdEndTask(FXObject*, FXSelector, void*);
	long onCmdSwitchTo(FXObject*, FXSelector, void*);
	long onCmdWinAction(FXObject*, FXSelector, void*);
	long onCmdGotoProc(FXObject*, FXSelector, void*);
	long onProcHeader(FXObject*, FXSelector, void*);
	long onProcListRight(FXObject*, FXSelector, void*);
	long onProcListKey(FXObject*, FXSelector, void*);
	long onCmdEndProc(FXObject*, FXSelector, void*);
	long onCmdPrio(FXObject*, FXSelector, void*);
	long onCmdAffinity(FXObject*, FXSelector, void*);
	long onCmdTray(FXObject*, FXSelector, void*);
	long onClose(FXObject*, FXSelector, void*);
};

FXDEFMAP(TaskMgr) TaskMgrMap[] = {
	FXMAPFUNC(SEL_TIMEOUT, TaskMgr::ID_TIMER, TaskMgr::onTimer),
	FXMAPFUNC(SEL_TIMEOUT, TaskMgr::ID_MINCHECK, TaskMgr::onMinCheck),
	FXMAPFUNC(SEL_TIMEOUT, TaskMgr::ID_CLOSECHECK, TaskMgr::onCloseCheck),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_TABS, TaskMgr::onTabs),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_NEWTASK, TaskMgr::onCmdNewTask),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_QUIT, TaskMgr::onCmdQuit),
	FXMAPFUNC(SEL_CLOSE, 0, TaskMgr::onClose),
	FXMAPFUNCS(SEL_COMMAND, TaskMgr::ID_ONTOP, TaskMgr::ID_HIDEMIN, TaskMgr::onCmdOption),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_KERNEL, TaskMgr::onCmdOption),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_REFRESH, TaskMgr::onCmdRefresh),
	FXMAPFUNCS(SEL_COMMAND, TaskMgr::ID_SPEED_HIGH, TaskMgr::ID_SPEED_PAUSE, TaskMgr::onCmdSpeed),
	FXMAPFUNCS(SEL_COMMAND, TaskMgr::ID_VIEW_BIG, TaskMgr::ID_VIEW_DETAILS, TaskMgr::onCmdAppView),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_SELCOLS, TaskMgr::onCmdSelCols),
	FXMAPFUNCS(SEL_COMMAND, TaskMgr::ID_CPU_ONE, TaskMgr::ID_CPU_EACH, TaskMgr::onCmdCpuHist),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_ABOUT, TaskMgr::onCmdAbout),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, TaskMgr::ID_APPLIST, TaskMgr::onAppListRight),
	FXMAPFUNC(SEL_DOUBLECLICKED, TaskMgr::ID_APPLIST, TaskMgr::onAppListDbl),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_ENDTASK, TaskMgr::onCmdEndTask),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_SWITCHTO, TaskMgr::onCmdSwitchTo),
	FXMAPFUNCS(SEL_COMMAND, TaskMgr::ID_BRINGFRONT, TaskMgr::ID_TILEV, TaskMgr::onCmdWinAction),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_GOTOPROC, TaskMgr::onCmdGotoProc),
	FXMAPFUNC(SEL_COMMAND, TMList::ID_HEADERCLICK, TaskMgr::onProcHeader),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, TaskMgr::ID_PROCLIST, TaskMgr::onProcListRight),
	FXMAPFUNC(SEL_KEYPRESS, TaskMgr::ID_PROCLIST, TaskMgr::onProcListKey),
	FXMAPFUNCS(SEL_COMMAND, TaskMgr::ID_ENDPROC, TaskMgr::ID_ENDTREE, TaskMgr::onCmdEndProc),
	FXMAPFUNCS(SEL_COMMAND, TaskMgr::ID_PRIO_RT, TaskMgr::ID_PRIO_LOW, TaskMgr::onCmdPrio),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_AFFINITY, TaskMgr::onCmdAffinity),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_TRAY, TaskMgr::onCmdTray),
	FXMAPFUNC(SEL_COMMAND, TaskMgr::ID_RESTORE, TaskMgr::onCmdTray),
};
FXIMPLEMENT(TaskMgr, FXMainWindow, TaskMgrMap, ARRAYNUMBER(TaskMgrMap))

TaskMgr::TaskMgr(FXApp* app)
	: FXMainWindow(app, TR("Windows Task Manager", "Windows Task-Manager"), NULL, NULL, DECOR_ALL, 0, 0, 412, 450),
	  tray(NULL), trayToggle(0), commitPeak(0), speed(1000), onTop(true), minOnUse(true), hideMin(true),
	  kernelTimes(false), cpuEach(false), appView(2), sudoAsked(false), shownAt(0) {
	icon16 = new FXPNGIcon(app, resico_taskmgr16);
	icon32 = new FXPNGIcon(app, resico_taskmgr32);
	setIcon(icon32);
	setMiniIcon(icon16);
	warnIcon = new FXPNGIcon(app, resico_msg_warning);
	errIcon = new FXPNGIcon(app, resico_msg_error);

	for (int i = 0; i < 2; i++) trayIcons[i] = new FXIcon(app, NULL, 0, IMAGE_OWNED | IMAGE_KEEP | IMAGE_OPAQUE, 16, 16);

	loadSettings();
	buildMenus();

	// Statusleiste
	FXHorizontalFrame* sb = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0);
	sbProcs = new FXLabel(sb, "", NULL, FRAME_SUNKEN | JUSTIFY_LEFT | LAYOUT_FIX_WIDTH, 0, 0, 84, 0, 3, 3, 1, 1);
	sbCpu = new FXLabel(sb, "", NULL, FRAME_SUNKEN | JUSTIFY_LEFT | LAYOUT_FIX_WIDTH, 0, 0, 112, 0, 3, 3, 1, 1);
	sbMem = new FXLabel(sb, "", NULL, FRAME_SUNKEN | JUSTIFY_LEFT | LAYOUT_FILL_X, 0, 0, 0, 0, 3, 3, 1, 1);
	new I2KDragCorner(sb);

	FXVerticalFrame* body = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 6, 6, 6, 4);
	tabs = new FXTabBook(body, this, ID_TABS, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
	new FXTabItem(tabs, TR("Applications", "Anwendungen"), NULL);
	buildAppsTab(tabs);
	new FXTabItem(tabs, TR("Processes", "Prozesse"), NULL);
	buildProcsTab(tabs);
	new FXTabItem(tabs, TR("Performance", "Systemleistung"), NULL);
	buildPerfTab(tabs);

	tray = new I2KTrayIcon(app, TR("CPU Usage: 0%", "CPU-Auslastung: 0%"), trayIcons[0], NULL, this, ID_TRAY,
	                       TRAY_CMD_ON_LEFT | TRAY_MENU_ON_RIGHT);
	FXMenuPane* trayMenu = new FXMenuPane(this);
	new FXMenuCommand(trayMenu, TR("&Restore", "&Wiederherstellen"), NULL, this, ID_RESTORE);
	new FXMenuCheck(trayMenu, TR("&Always On Top", "&Immer im Vordergrund"), this, ID_ONTOP);
	new FXMenuSeparator(trayMenu);
	new FXMenuCommand(trayMenu, TR("E&xit Task Manager", "Task-Manager &beenden"), NULL, this, ID_QUIT);
	tray->setMenu(trayMenu);

	getAccelTable()->addAccel(MKUINT(KEY_F5, 0), this, FXSEL(SEL_COMMAND, ID_REFRESH));
}

TaskMgr::~TaskMgr() {
	getApp()->removeTimeout(this, ID_TIMER);
	getApp()->removeTimeout(this, ID_MINCHECK);
	getApp()->removeTimeout(this, ID_CLOSECHECK);
}

void TaskMgr::loadSettings() {
	FXRegistry& r = getApp()->reg();
	speed = r.readIntEntry("Settings", "speed", 1000);
	onTop = r.readIntEntry("Settings", "ontop", 1) != 0;
	minOnUse = r.readIntEntry("Settings", "minonuse", 1) != 0;
	hideMin = r.readIntEntry("Settings", "hidemin", 1) != 0;
	kernelTimes = r.readIntEntry("Settings", "kernel", 0) != 0;
	cpuEach = r.readIntEntry("Settings", "cpueach", 0) != 0;
	appView = r.readIntEntry("Settings", "appview", 2);
	sortCol = r.readIntEntry("Settings", "sortcol", -1);
	sortDesc = r.readIntEntry("Settings", "sortdesc", 0) != 0;
	FXString cols = r.readStringEntry("Settings", "columns", "");
	visibleCols.clear();
	if (cols.empty()) {
		for (int i = 0; i < COL_COUNT; i++) if (columns[i].defaultOn) visibleCols.push_back(i);
	} else {
		visibleCols.push_back(COL_NAME);
		for (FXint i = 0; i < cols.contains(',') + 1; i++) {
			int c = FXIntVal(cols.section(',', i));
			if (c > COL_NAME && c < COL_COUNT) visibleCols.push_back(c);
		}
	}
}

void TaskMgr::saveSettings() {
	FXRegistry& r = getApp()->reg();
	r.writeIntEntry("Settings", "speed", speed);
	r.writeIntEntry("Settings", "ontop", onTop);
	r.writeIntEntry("Settings", "minonuse", minOnUse);
	r.writeIntEntry("Settings", "hidemin", hideMin);
	r.writeIntEntry("Settings", "kernel", kernelTimes);
	r.writeIntEntry("Settings", "cpueach", cpuEach);
	r.writeIntEntry("Settings", "appview", appView);
	r.writeIntEntry("Settings", "sortcol", sortCol);
	r.writeIntEntry("Settings", "sortdesc", sortDesc);
	r.writeIntEntry("Settings", "tab", tabs->getCurrent());
	FXString cols;
	for (size_t i = 1; i < visibleCols.size(); i++) {
		if (!cols.empty()) cols += ",";
		cols += FXStringVal(visibleCols[i]);
	}
	r.writeStringEntry("Settings", "columns", cols.text());
	if (shown() && !isMinimized()) {
		r.writeIntEntry("Settings", "x", getX());
		r.writeIntEntry("Settings", "y", getY());
		r.writeIntEntry("Settings", "w", getWidth());
		r.writeIntEntry("Settings", "h", getHeight());
	}
	r.write();
}

void TaskMgr::buildMenus() {
	menubar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);

	fileMenu = new FXMenuPane(this);
	new FXMenuCommand(fileMenu, TR("&New Task (Run...)", "&Neuer Task (Ausführen...)"), NULL, this, ID_NEWTASK);
	new FXMenuSeparator(fileMenu);
	new FXMenuCommand(fileMenu, TR("E&xit Task Manager", "Task-Manager &beenden"), NULL, this, ID_QUIT);
	new FXMenuTitle(menubar, TR("&File", "&Datei"), NULL, fileMenu);

	optMenu = new FXMenuPane(this);
	chkOnTop = new FXMenuCheck(optMenu, TR("&Always On Top", "&Immer im Vordergrund"), this, ID_ONTOP);
	chkMinOnUse = new FXMenuCheck(optMenu, TR("&Minimize On Use", "&Minimieren bei Benutzung"), this, ID_MINONUSE);
	chkHideMin = new FXMenuCheck(optMenu, TR("&Hide When Minimized", "&Ausblenden wenn minimiert"), this, ID_HIDEMIN);
	new FXMenuTitle(menubar, TR("&Options", "&Optionen"), NULL, optMenu);

	viewMenu = new FXMenuPane(this);
	new FXMenuCommand(viewMenu, TR("&Refresh Now\tF5", "&Jetzt aktualisieren\tF5"), NULL, this, ID_REFRESH);
	speedMenu = new FXMenuPane(this);
	radHigh = new FXMenuRadio(speedMenu, TR("&High", "&Hoch"), this, ID_SPEED_HIGH);
	radNormal = new FXMenuRadio(speedMenu, TR("&Normal", "&Normal"), this, ID_SPEED_NORMAL);
	radLow = new FXMenuRadio(speedMenu, TR("&Low", "&Niedrig"), this, ID_SPEED_LOW);
	radPause = new FXMenuRadio(speedMenu, TR("&Paused", "&Angehalten"), this, ID_SPEED_PAUSE);
	new FXMenuCascade(viewMenu, TR("&Update Speed", "Aktualisierungs&geschwindigkeit"), NULL, speedMenu);
	viewSep = new FXMenuSeparator(viewMenu);
	radBig = new FXMenuRadio(viewMenu, TR("Lar&ge Icons", "&Große Symbole"), this, ID_VIEW_BIG);
	radSmall = new FXMenuRadio(viewMenu, TR("S&mall Icons", "&Kleine Symbole"), this, ID_VIEW_SMALL);
	radDetails = new FXMenuRadio(viewMenu, TR("&Details", "&Details"), this, ID_VIEW_DETAILS);
	cmdSelCols = new FXMenuCommand(viewMenu, TR("&Select Columns...", "&Spalten auswählen..."), NULL, this, ID_SELCOLS);
	cpuHistMenu = new FXMenuPane(this);
	radCpuOne = new FXMenuRadio(cpuHistMenu, TR("&One Graph, All CPUs", "&Ein Diagramm, alle CPUs"), this, ID_CPU_ONE);
	radCpuEach = new FXMenuRadio(cpuHistMenu, TR("One Graph &Per CPU", "Ein Diagramm &pro CPU"), this, ID_CPU_EACH);
	cascCpuHist = new FXMenuCascade(viewMenu, TR("&CPU History", "&CPU-Verlauf"), NULL, cpuHistMenu);
	chkKernel = new FXMenuCheck(viewMenu, TR("&Show Kernel Times", "&Kernel-Zeiten anzeigen"), this, ID_KERNEL);
	new FXMenuTitle(menubar, TR("&View", "&Ansicht"), NULL, viewMenu);

	winMenu = new FXMenuPane(this);
	new FXMenuCommand(winMenu, TR("Tile &Horizontally", "&Untereinander"), NULL, this, ID_TILEH);
	new FXMenuCommand(winMenu, TR("Tile &Vertically", "&Nebeneinander"), NULL, this, ID_TILEV);
	new FXMenuCommand(winMenu, TR("&Minimize", "&Minimieren"), NULL, this, ID_MINIMIZE);
	new FXMenuCommand(winMenu, TR("Ma&ximize", "Ma&ximieren"), NULL, this, ID_MAXIMIZE);
	new FXMenuCommand(winMenu, TR("&Cascade", "Ü&berlappend"), NULL, this, ID_CASCADE);
	new FXMenuCommand(winMenu, TR("&Bring To Front", "In den &Vordergrund"), NULL, this, ID_BRINGFRONT);
	winTitle = new FXMenuTitle(menubar, TR("&Windows", "&Fenster"), NULL, winMenu);

	helpMenu = new FXMenuPane(this);
	FXMenuCommand* topics = new FXMenuCommand(helpMenu, TR("Task Manager &Help Topics", "&Hilfethemen"), NULL, NULL, 0);
	topics->disable();
	new FXMenuSeparator(helpMenu);
	new FXMenuCommand(helpMenu, TR("&About Task Manager", "&Info"), NULL, this, ID_ABOUT);
	new FXMenuTitle(menubar, "&?", NULL, helpMenu);
}

FXVerticalFrame* TaskMgr::buildAppsTab(FXComposite* p) {
	FXVerticalFrame* f = new FXVerticalFrame(p, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 10, 10, 10, 10, 0, 8);
	FXVerticalFrame* lf = new FXVerticalFrame(f, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
	appList = new TMList(lf, this, ID_APPLIST, ICONLIST_DETAILED | ICONLIST_EXTENDEDSELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FXHorizontalFrame* btns = new FXHorizontalFrame(f, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 0, 0, 6, 0);
	appList->appendHeader(TR("Task", "Task"), NULL, 240);
	appList->appendHeader(TR("Status", "Status"), NULL, 96);
	new I2KButton(btns, TR("&End Task", "Task &beenden"), NULL, this, ID_ENDTASK, BUTTON_NORMAL, 0, 0, 0, 0, 10, 10, 3, 3);
	new I2KButton(btns, TR("&Switch To", "&Wechseln zu"), NULL, this, ID_SWITCHTO, BUTTON_NORMAL, 0, 0, 0, 0, 10, 10, 3, 3);
	new I2KButton(btns, TR("&New Task...", "&Neuer Task..."), NULL, this, ID_NEWTASK, BUTTON_NORMAL, 0, 0, 0, 0, 10, 10, 3, 3);
	return f;
}

FXVerticalFrame* TaskMgr::buildProcsTab(FXComposite* p) {
	FXVerticalFrame* f = new FXVerticalFrame(p, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 10, 10, 10, 10, 0, 8);
	FXVerticalFrame* lf = new FXVerticalFrame(f, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
	procList = new TMList(lf, this, ID_PROCLIST, ICONLIST_DETAILED | ICONLIST_SINGLESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FXHorizontalFrame* btns = new FXHorizontalFrame(f, LAYOUT_RIGHT, 0, 0, 0, 0, 0, 0, 0, 0);
	procList->setSortFunc(procSortFunc);
	new I2KButton(btns, TR("&End Process", "Prozess &beenden"), NULL, this, ID_ENDPROC, BUTTON_NORMAL, 0, 0, 0, 0, 10, 10, 3, 3);
	applyColumns();
	return f;
}

FXLabel* TaskMgr::valueRow(FXMatrix* m, const char* en, const char* de) {
	new FXLabel(m, TR(en, de), NULL, JUSTIFY_LEFT | LAYOUT_FILL_COLUMN, 0, 0, 0, 0, 0, 8, 0, 0);
	return new FXLabel(m, "0", NULL, JUSTIFY_RIGHT | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN, 0, 0, 0, 0, 0, 0, 0, 0);
}

FXVerticalFrame* TaskMgr::buildPerfTab(FXComposite* p) {
	FXVerticalFrame* f = new FXVerticalFrame(p, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 10, 10, 8, 10, 0, 6);

	FXHorizontalFrame* r1 = new FXHorizontalFrame(f, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0);
	I2KGroupBox* g = new I2KGroupBox(r1, TR("CPU Usage", "CPU-Nutzung"), GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_Y | LAYOUT_FIX_WIDTH, 0, 0, 92, 0, 8, 8, 4, 8);
	FXVerticalFrame* box = new FXVerticalFrame(g, FRAME_SUNKEN | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
	cpuMeter = new Meter(box);
	g = new I2KGroupBox(r1, TR("CPU Usage History", "Verlauf der CPU-Auslastung"), GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 8, 8, 4, 8);
	cpuGraphs = new FXHorizontalFrame(g, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0);
	FXVerticalFrame* gbox = new FXVerticalFrame(cpuGraphs, FRAME_SUNKEN | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
	cpuGraphAll = new Graph(gbox, FXRGB(0, 255, 0));
	cpuGraphAll->main = &cpuHist;
	cpuEachHist.resize(ncpu);
	cpuEachKernHist.resize(ncpu);
	for (int i = 0; i < ncpu; i++) {
		FXVerticalFrame* eb = new FXVerticalFrame(cpuGraphs, FRAME_SUNKEN | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
		Graph* gr = new Graph(eb, FXRGB(0, 255, 0));
		gr->main = &cpuEachHist[i];
		cpuGraphEach.push_back(gr);
	}

	FXHorizontalFrame* r2 = new FXHorizontalFrame(f, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0);
	g = new I2KGroupBox(r2, TR("MEM Usage", "MEM-Nutzung"), GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_Y | LAYOUT_FIX_WIDTH, 0, 0, 92, 0, 8, 8, 4, 8);
	box = new FXVerticalFrame(g, FRAME_SUNKEN | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
	memMeter = new Meter(box);
	g = new I2KGroupBox(r2, TR("Memory Usage History", "Verlauf der Speicherauslastung"), GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 8, 8, 4, 8);
	gbox = new FXVerticalFrame(g, FRAME_SUNKEN | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
	memGraph = new Graph(gbox, FXRGB(255, 255, 0));
	memGraph->main = &memHist;

	FXMatrix* m = new FXMatrix(f, 2, MATRIX_BY_COLUMNS | PACK_UNIFORM_WIDTH | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 8, 4);
	g = new I2KGroupBox(m, TR("Totals", "Insgesamt"), GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN, 0, 0, 0, 0, 8, 8, 2, 4);
	FXMatrix* vm = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
	lHandles = valueRow(vm, "Handles", "Handles");
	lThreads = valueRow(vm, "Threads", "Threads");
	lProcs = valueRow(vm, "Processes", "Prozesse");
	g = new I2KGroupBox(m, TR("Physical Memory (K)", "Physikalischer Speicher (K)"), GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN, 0, 0, 0, 0, 8, 8, 2, 4);
	vm = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
	lPhysTotal = valueRow(vm, "Total", "Insgesamt");
	lPhysAvail = valueRow(vm, "Available", "Verfügbar");
	lPhysCache = valueRow(vm, "System Cache", "Systemcache");
	g = new I2KGroupBox(m, TR("Commit Charge (K)", "Zugesicherter Speicher (K)"), GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN, 0, 0, 0, 0, 8, 8, 2, 4);
	vm = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
	lCommitTotal = valueRow(vm, "Total", "Insgesamt");
	lCommitLimit = valueRow(vm, "Limit", "Grenzwert");
	lCommitPeak = valueRow(vm, "Peak", "Maximalwert");
	g = new I2KGroupBox(m, TR("Kernel Memory (K)", "Kernel-Speicher (K)"), GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN, 0, 0, 0, 0, 8, 8, 2, 4);
	vm = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
	lKernTotal = valueRow(vm, "Total", "Insgesamt");
	lKernPaged = valueRow(vm, "Paged", "Ausgelagert");
	lKernNonpaged = valueRow(vm, "Nonpaged", "Nicht ausgelagert");
	return f;
}

void TaskMgr::applyColumns() {
	while (procList->getNumHeaders() > 0) procList->removeHeader(0);
	for (size_t i = 0; i < visibleCols.size(); i++) {
		const ColumnDef& c = columns[visibleCols[i]];
		procList->appendHeader(TR(c.en, c.de), NULL, c.width);
	}
	procList->clearItems();
}

void TaskMgr::create() {
	FXMainWindow::create();
	// FOX 1.6 setzt _NET_WM_PID nicht selbst
	unsigned long mypid = (unsigned long)getpid();
	XChangeProperty(dpy, id(), A("_NET_WM_PID"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&mypid, 1);
	XSetSelectionOwner(dpy, A("_ICE2K_TASKMGR"), id(), CurrentTime);
	icon16->create();
	icon32->create();
	warnIcon->create();
	errIcon->create();
	for (int i = 0; i < 2; i++) trayIcons[i]->create();
	tray->create();

	FXRegistry& r = getApp()->reg();
	int w = r.readIntEntry("Settings", "w", 0), h = r.readIntEntry("Settings", "h", 0);
	if (w > 200 && h > 200) {
		int x = r.readIntEntry("Settings", "x", 0), y = r.readIntEntry("Settings", "y", 0);
		if (x < 0 || y < 0 || x > getRoot()->getWidth() - 50 || y > getRoot()->getHeight() - 50) { x = 40; y = 40; }
		position(x, y, w, h);
		show();
	} else {
		show(PLACEMENT_SCREEN);
	}
	int tab = r.readIntEntry("Settings", "tab", 0);
	if (tab >= 0 && tab < 3) tabs->setCurrent(tab);

	updateMenus();
	setOnTop(onTop);
	refresh();
	startTimer();
	getApp()->addTimeout(this, ID_MINCHECK, 300);
}

void TaskMgr::startTimer() {
	getApp()->removeTimeout(this, ID_TIMER);
	if (speed > 0) getApp()->addTimeout(this, ID_TIMER, speed);
}

void TaskMgr::setOnTop(bool on) {
	onTop = on;
	sendWmMessage(id(), A("_NET_WM_STATE"), on ? 1 : 0, A("_NET_WM_STATE_ABOVE"), 0, 2);
}

// Menüs an die Registerkarte anpassen (wie im Original wechselt der
// Inhalt von "Ansicht" und das Menü "Fenster" gibt es nur bei
// "Anwendungen")
void TaskMgr::updateMenus() {
	int tab = tabs->getCurrent();
	chkOnTop->setCheck(onTop);
	chkMinOnUse->setCheck(minOnUse);
	chkHideMin->setCheck(hideMin);
	chkKernel->setCheck(kernelTimes);
	radHigh->setCheck(speed == 500);
	radNormal->setCheck(speed == 1000);
	radLow->setCheck(speed == 4000);
	radPause->setCheck(speed == 0);
	radBig->setCheck(appView == 0);
	radSmall->setCheck(appView == 1);
	radDetails->setCheck(appView == 2);
	radCpuOne->setCheck(!cpuEach);
	radCpuEach->setCheck(cpuEach);

	if (tab == 0) { radBig->show(); radSmall->show(); radDetails->show(); winTitle->show(); }
	else { radBig->hide(); radSmall->hide(); radDetails->hide(); winTitle->hide(); }
	if (tab == 1) cmdSelCols->show(); else cmdSelCols->hide();
	if (tab == 2) { cascCpuHist->show(); chkKernel->show(); } else { cascCpuHist->hide(); chkKernel->hide(); }
	if (ncpu < 2) cascCpuHist->hide();
	menubar->recalc();
	viewMenu->recalc();

	appList->setListStyle((appList->getListStyle() & ~(ICONLIST_DETAILED | ICONLIST_MINI_ICONS | ICONLIST_BIG_ICONS)) |
	                      (appView == 0 ? ICONLIST_BIG_ICONS : appView == 1 ? ICONLIST_MINI_ICONS : ICONLIST_DETAILED));

	// CPU-Diagramme
	if (cpuEach && ncpu > 1) {
		cpuGraphAll->getParent()->hide();
		for (size_t i = 0; i < cpuGraphEach.size(); i++) cpuGraphEach[i]->getParent()->show();
	} else {
		cpuGraphAll->getParent()->show();
		for (size_t i = 0; i < cpuGraphEach.size(); i++) cpuGraphEach[i]->getParent()->hide();
	}
	cpuGraphAll->kernel = kernelTimes ? &cpuKernHist : NULL;
	for (int i = 0; i < (int)cpuGraphEach.size(); i++) cpuGraphEach[i]->kernel = kernelTimes ? &cpuEachKernHist[i] : NULL;
	cpuMeter->showKernel = kernelTimes;
	cpuGraphs->recalc();
	cpuGraphs->update();
	cpuMeter->update();
}

// ---------------------------------------------------------------------------
// Aktualisieren
// ---------------------------------------------------------------------------
void TaskMgr::refresh() {
	std::vector<CpuTimes> cur;
	readCpuTimes(cur);
	unsigned long long totalDelta = 0;
	double cpuUse = 0, kernUse = 0;
	if (!cur.empty()) {
		if (!lastCpu.empty()) {
			const CpuTimes& a = lastCpu[0];
			const CpuTimes& b = cur[0];
			totalDelta = b.total() - a.total();
			if (totalDelta) {
				cpuUse = 1.0 - (double)(b.idleAll() - a.idleAll()) / totalDelta;
				kernUse = (double)(b.kernel() - a.kernel()) / totalDelta;
			}
			for (int i = 0; i < ncpu && i + 1 < (int)cur.size() && i + 1 < (int)lastCpu.size(); i++) {
				const CpuTimes& pa = lastCpu[i + 1];
				const CpuTimes& pb = cur[i + 1];
				unsigned long long d = pb.total() - pa.total();
				double u = d ? 1.0 - (double)(pb.idleAll() - pa.idleAll()) / d : 0;
				double k = d ? (double)(pb.kernel() - pa.kernel()) / d : 0;
				cpuEachHist[i].push_back(u < 0 ? 0 : u);
				cpuEachKernHist[i].push_back(k < 0 ? 0 : k);
				if (cpuEachHist[i].size() > HISTORY_MAX) { cpuEachHist[i].pop_front(); cpuEachKernHist[i].pop_front(); }
			}
			if (cpuUse < 0) cpuUse = 0;
			cpuHist.push_back(cpuUse);
			cpuKernHist.push_back(kernUse);
			if (cpuHist.size() > HISTORY_MAX) { cpuHist.pop_front(); cpuKernHist.pop_front(); }
		}
		lastCpu = cur;
	}

	unsigned long long threadsSum = 0;
	sampleProcs(totalDelta, cur.empty() ? CpuTimes() : cur[0], threadsSum);
	int cpuPercent = (int)(cpuUse * 100 + 0.5);
	cpuMeter->value = cpuUse;
	cpuMeter->kvalue = kernUse;
	cpuMeter->text = fmt("%d %%", cpuPercent);

	refreshApps();
	refreshProcs();
	refreshPerf(threadsSum);
	updateTray(cpuPercent);

	sbProcs->setText(fmt("%s: %d", TR("Processes", "Prozesse"), (int)procs.size()));
	sbCpu->setText(fmt("%s: %d%%", TR("CPU Usage", "CPU-Auslastung"), cpuPercent));
	gridShift += 2;
}

void TaskMgr::refreshApps() {
	for (std::map<Window, AppWin>::iterator it = apps.begin(); it != apps.end(); ++it) it->second.seen = false;
	unsigned long n = 0;
	unsigned char* d = getProp(rootw, A("_NET_CLIENT_LIST"), XA_WINDOW, &n);
	if (d) {
		Window* list = (Window*)d;
		for (unsigned long i = 0; i < n; i++) {
			Window w = list[i];
			if (!isTaskWindow(w)) continue;
			std::map<Window, AppWin>::iterator it = apps.find(w);
			// eigene Nebenfenster (z.B. das CPU-Symbol, wenn kein
			// Infobereich da ist) gehören nicht in die Liste
			if (it == apps.end() && w != id() && windowPid(w) == getpid()) continue;
			if (it == apps.end()) {
				AppWin a;
				a.w = w;
				a.pid = windowPid(w);
				a.mini = windowIcon(getApp(), w, 16);
				a.big = windowIcon(getApp(), w, 32);
				if (w == id()) { a.mini = icon16; a.big = icon32; }
				a.title = windowTitle(w);
				a.seen = true;
				apps[w] = a;
				appOrder.push_back(w);
				appList->appendItem(a.title + "\t" + TR("Running", "Wird ausgeführt"), a.big, a.mini, (void*)(FXival)w);
			} else {
				it->second.seen = true;
				FXString t = windowTitle(w);
				if (t != it->second.title) {
					it->second.title = t;
					for (FXint k = 0; k < appList->getNumItems(); k++) {
						if ((Window)(FXival)appList->getItemData(k) == w) {
							appList->setItemText(k, t + "\t" + TR("Running", "Wird ausgeführt"));
							break;
						}
					}
				}
			}
		}
		XFree(d);
	}
	for (FXint k = appList->getNumItems() - 1; k >= 0; k--) {
		Window w = (Window)(FXival)appList->getItemData(k);
		std::map<Window, AppWin>::iterator it = apps.find(w);
		if (it == apps.end() || !it->second.seen) {
			appList->removeItem(k);
			if (it != apps.end()) {
				if (it->second.mini && it->second.mini != icon16) delete it->second.mini;
				if (it->second.big && it->second.big != icon32) delete it->second.big;
				apps.erase(it);
			}
			appOrder.erase(std::remove(appOrder.begin(), appOrder.end(), w), appOrder.end());
		}
	}
}

void TaskMgr::refreshProcs() {
	procList->setSortFunc(sortCol >= 0 ? procSortFunc : NULL);
	std::set<int> listed;
	for (FXint k = procList->getNumItems() - 1; k >= 0; k--) {
		int pid = (int)(FXival)procList->getItemData(k);
		std::map<int, Proc>::iterator it = procs.find(pid);
		if (it == procs.end()) { procList->removeItem(k); continue; }
		listed.insert(pid);
		FXString t;
		for (size_t c = 0; c < visibleCols.size(); c++) {
			if (c) t += "\t";
			t += cellText(it->second, visibleCols[c]);
		}
		if (procList->getItemText(k) != t) procList->setItemText(k, t);
	}
	for (std::map<int, Proc>::iterator it = procs.begin(); it != procs.end(); ++it) {
		if (listed.count(it->first)) continue;
		FXString t;
		for (size_t c = 0; c < visibleCols.size(); c++) {
			if (c) t += "\t";
			t += cellText(it->second, visibleCols[c]);
		}
		procList->appendItem(t, NULL, NULL, (void*)(FXival)it->first);
	}
	if (sortCol >= 0) procList->sortItems();
}

void TaskMgr::refreshPerf(unsigned long long threadsSum) {
	std::string mi;
	readFile("/proc/meminfo", mi);
	unsigned long long memTotal = meminfoKB(mi, "MemTotal:");
	unsigned long long memAvail = meminfoKB(mi, "MemAvailable:");
	unsigned long long cached = meminfoKB(mi, "\nCached:") + meminfoKB(mi, "Buffers:");
	unsigned long long swapTotal = meminfoKB(mi, "SwapTotal:");
	unsigned long long commit = meminfoKB(mi, "Committed_AS:");
	unsigned long long limit = memTotal + swapTotal;
	unsigned long long sRecl = meminfoKB(mi, "SReclaimable:");
	unsigned long long sUnrecl = meminfoKB(mi, "SUnreclaim:");
	unsigned long long kstack = meminfoKB(mi, "KernelStack:");
	unsigned long long ptables = meminfoKB(mi, "PageTables:");
	if (commit > commitPeak) commitPeak = commit;

	std::string fnr;
	unsigned long long handles = 0;
	if (readFile("/proc/sys/fs/file-nr", fnr)) handles = strtoull(fnr.c_str(), NULL, 10);

	lHandles->setText(fmt("%llu", handles));
	lThreads->setText(fmt("%llu", threadsSum));
	lProcs->setText(fmt("%d", (int)procs.size()));
	lPhysTotal->setText(fmt("%llu", memTotal));
	lPhysAvail->setText(fmt("%llu", memAvail));
	lPhysCache->setText(fmt("%llu", cached));
	lCommitTotal->setText(fmt("%llu", commit));
	lCommitLimit->setText(fmt("%llu", limit));
	lCommitPeak->setText(fmt("%llu", commitPeak));
	lKernTotal->setText(fmt("%llu", sRecl + sUnrecl + kstack + ptables));
	lKernPaged->setText(fmt("%llu", sRecl));
	lKernNonpaged->setText(fmt("%llu", sUnrecl + kstack + ptables));

	double memUse = limit ? (double)commit / limit : 0;
	if (memUse > 1) memUse = 1;
	memMeter->value = memUse;
	memMeter->text = fmt("%lluK", commit);
	memHist.push_back(memUse);
	if (memHist.size() > HISTORY_MAX) memHist.pop_front();

	sbMem->setText(fmt("%s: %lluK / %lluK", TR("Mem Usage", "Zugesicherter Speicher"), commit, limit));

	if (tabs->getCurrent() == 2) {
		cpuMeter->update();
		memMeter->update();
		cpuGraphAll->update();
		for (size_t i = 0; i < cpuGraphEach.size(); i++) cpuGraphEach[i]->update();
		memGraph->update();
	}
}

// CPU-Anzeige im Infobereich: grüner Balken wie im Original
void TaskMgr::updateTray(int cpuPercent) {
	if (!tray) return;
	FXIcon* ic = trayIcons[trayToggle];
	trayToggle ^= 1;
	int lit = (cpuPercent * 14 + 50) / 100;
	for (int y = 0; y < 16; y++) {
		for (int x = 0; x < 16; x++) {
			FXColor c = FXRGB(0, 0, 0);
			bool inner = x >= 4 && x <= 11 && y >= 1 && y <= 14;
			if (!inner) c = FXRGB(0, 0, 0);
			else {
				int seg = 14 - y;   // 0 unten
				if (seg < lit) c = FXRGB(0, 255, 0);
				else if ((y % 2) == 0) c = FXRGB(0, 128, 64);
			}
			if (x < 3 || x > 12) c = FXRGB(212, 208, 200);
			ic->setPixel(x, y, c);
		}
	}
	ic->render();
	tray->setIcon(ic);
	tray->setText(fmt("%s: %d%%", TR("CPU Usage", "CPU-Auslastung"), cpuPercent));
}

long TaskMgr::onTimer(FXObject*, FXSelector, void*) {
	refresh();
	if (speed > 0) getApp()->addTimeout(this, ID_TIMER, speed);
	return 1;
}

static bool isIconic(Window w) {
	unsigned long n = 0;
	Atom wmState = A("WM_STATE");
	unsigned char* d = getProp(w, wmState, wmState, &n);
	bool r = false;
	if (d && n) r = ((unsigned long*)d)[0] == 3;   // IconicState
	if (d) XFree(d);
	return r;
}

long TaskMgr::onMinCheck(FXObject*, FXSelector, void*) {
	// "Ausblenden wenn minimiert": dann bleibt nur das Symbol im Infobereich
	if (hideMin && shown() && isIconic(id()) && FXThread::time() > shownAt + 1500000000LL) hide();
	getApp()->addTimeout(this, ID_MINCHECK, 300);
	return 1;
}

void TaskMgr::showUnderTray() {
	shownAt = FXThread::time();
	show();
	restore();
	sendWmMessage(id(), A("_NET_ACTIVE_WINDOW"), 2, CurrentTime, 0);
	if (onTop) setOnTop(true);
	refresh();
}

long TaskMgr::onCmdTray(FXObject*, FXSelector, void*) {
	showUnderTray();
	return 1;
}

long TaskMgr::onTabs(FXObject*, FXSelector, void*) {
	updateMenus();
	refresh();
	return 1;
}

long TaskMgr::onCmdNewTask(FXObject*, FXSelector, void*) {
	runDetached("runbox");
	return 1;
}

long TaskMgr::onClose(FXObject*, FXSelector, void*) {
	saveSettings();
	getApp()->exit(0);
	return 1;
}

long TaskMgr::onCmdQuit(FXObject* s, FXSelector sel, void* p) {
	return onClose(s, sel, p);
}

long TaskMgr::onCmdOption(FXObject*, FXSelector sel, void*) {
	switch (FXSELID(sel)) {
	case ID_ONTOP: setOnTop(!onTop); break;
	case ID_MINONUSE: minOnUse = !minOnUse; break;
	case ID_HIDEMIN: hideMin = !hideMin; break;
	case ID_KERNEL: kernelTimes = !kernelTimes; break;
	}
	updateMenus();
	return 1;
}

long TaskMgr::onCmdRefresh(FXObject*, FXSelector, void*) {
	refresh();
	return 1;
}

long TaskMgr::onCmdSpeed(FXObject*, FXSelector sel, void*) {
	switch (FXSELID(sel)) {
	case ID_SPEED_HIGH: speed = 500; break;
	case ID_SPEED_NORMAL: speed = 1000; break;
	case ID_SPEED_LOW: speed = 4000; break;
	case ID_SPEED_PAUSE: speed = 0; break;
	}
	startTimer();
	updateMenus();
	return 1;
}

long TaskMgr::onCmdAppView(FXObject*, FXSelector sel, void*) {
	appView = FXSELID(sel) - ID_VIEW_BIG;
	updateMenus();
	return 1;
}

long TaskMgr::onCmdCpuHist(FXObject*, FXSelector sel, void*) {
	cpuEach = FXSELID(sel) == ID_CPU_EACH;
	updateMenus();
	return 1;
}

long TaskMgr::onCmdAbout(FXObject*, FXSelector, void*) {
	runDetached("ice2kver");
	return 1;
}

// ---------------------------------------------------------------------------
// Anwendungen
// ---------------------------------------------------------------------------
std::vector<Window> TaskMgr::selectedApps() {
	std::vector<Window> v;
	for (FXint k = 0; k < appList->getNumItems(); k++)
		if (appList->isItemSelected(k)) v.push_back((Window)(FXival)appList->getItemData(k));
	if (v.empty() && appList->getCurrentItem() >= 0)
		v.push_back((Window)(FXival)appList->getItemData(appList->getCurrentItem()));
	return v;
}

long TaskMgr::onAppListDbl(FXObject* s, FXSelector, void* p) {
	return onCmdSwitchTo(s, 0, p);
}

long TaskMgr::onAppListRight(FXObject*, FXSelector, void* ptr) {
	FXEvent* ev = (FXEvent*)ptr;
	FXint idx = appList->getItemAt(ev->win_x, ev->win_y);
	if (idx < 0) return 1;
	if (!appList->isItemSelected(idx)) {
		appList->killSelection();
		appList->selectItem(idx);
		appList->setCurrentItem(idx);
	}
	FXMenuPane pane(this);
	new FXMenuCommand(&pane, TR("&Switch To", "&Wechseln zu"), NULL, this, ID_SWITCHTO);
	new FXMenuCommand(&pane, TR("&Bring To Front", "In den &Vordergrund"), NULL, this, ID_BRINGFRONT);
	new FXMenuSeparator(&pane);
	new FXMenuCommand(&pane, TR("Mi&nimize", "Mi&nimieren"), NULL, this, ID_MINIMIZE);
	new FXMenuCommand(&pane, TR("Ma&ximize", "Ma&ximieren"), NULL, this, ID_MAXIMIZE);
	if (selectedApps().size() > 1) {
		new FXMenuCommand(&pane, TR("&Cascade", "Ü&berlappend"), NULL, this, ID_CASCADE);
		new FXMenuCommand(&pane, TR("Tile &Horizontally", "&Untereinander"), NULL, this, ID_TILEH);
		new FXMenuCommand(&pane, TR("Tile &Vertically", "&Nebeneinander"), NULL, this, ID_TILEV);
	}
	new FXMenuSeparator(&pane);
	new FXMenuCommand(&pane, TR("&End Task", "Task &beenden"), NULL, this, ID_ENDTASK);
	new FXMenuSeparator(&pane);
	new FXMenuCommand(&pane, TR("&Go To Process", "&Gehe zu Prozess"), NULL, this, ID_GOTOPROC);
	pane.create();
	pane.popup(NULL, ev->root_x, ev->root_y);
	getApp()->runModalWhileShown(&pane);
	return 1;
}

long TaskMgr::onCmdSwitchTo(FXObject*, FXSelector, void*) {
	std::vector<Window> v = selectedApps();
	if (v.empty()) return 1;
	sendWmMessage(v[0], A("_NET_ACTIVE_WINDOW"), 2, CurrentTime, id());
	if (minOnUse && v[0] != id()) minimize();
	return 1;
}

long TaskMgr::onCmdEndTask(FXObject*, FXSelector, void*) {
	std::vector<Window> v = selectedApps();
	FXlong now = FXThread::time();
	for (size_t i = 0; i < v.size(); i++) {
		if (v[i] == id()) { onClose(NULL, 0, NULL); return 1; }
		sendWmMessage(v[i], A("_NET_CLOSE_WINDOW"), CurrentTime, 2);
		pendingClose[v[i]] = now;
	}
	if (!v.empty()) {
		getApp()->removeTimeout(this, ID_CLOSECHECK);
		getApp()->addTimeout(this, ID_CLOSECHECK, 500);
	}
	return 1;
}

// Reagiert ein Programm nach 5 Sekunden nicht auf "Task beenden", bietet
// der Task-Manager wie im Original an, es sofort zu beenden.
long TaskMgr::onCloseCheck(FXObject*, FXSelector, void*) {
	FXlong now = FXThread::time();
	std::vector<Window> stuck;
	for (std::map<Window, FXlong>::iterator it = pendingClose.begin(); it != pendingClose.end();) {
		if (!windowExists(it->first)) { pendingClose.erase(it++); continue; }
		if (now - it->second > 5000000000LL) { stuck.push_back(it->first); pendingClose.erase(it++); continue; }
		++it;
	}
	for (size_t i = 0; i < stuck.size(); i++) {
		Window w = stuck[i];
		int pid = windowPid(w);
		FXString title = windowTitle(w);
		FXString text = TR(
			"This program is not responding.\n\n"
			"To return to Windows and check the status of the program, click Cancel.\n\n"
			"If you choose to end the program immediately, you will lose any unsaved data.\n"
			"To end the program now, click End Now.",
			"Dieses Programm reagiert nicht.\n\n"
			"Klicken Sie auf \"Abbrechen\", um zu Windows zurückzukehren und den Status\n"
			"des Programms zu überprüfen.\n\n"
			"Wenn Sie das Programm sofort beenden, gehen alle nicht gespeicherten Daten\n"
			"verloren. Klicken Sie auf \"Sofort beenden\", um das Programm jetzt zu beenden.");
		if (askBox(this, TR("End Program - ", "Programm beenden - ") + title, text, warnIcon,
		           TR("&End Now", "&Sofort beenden"), TR("Cancel", "Abbrechen"))) {
			if (pid > 0) killPid(pid);
			else XKillClient(dpy, w);
			XFlush(dpy);
		}
	}
	if (!pendingClose.empty()) getApp()->addTimeout(this, ID_CLOSECHECK, 500);
	refresh();
	return 1;
}

void TaskMgr::arrangeWindows(int mode) {
	std::vector<Window> v = selectedApps();
	if (v.empty()) return;
	long wx = 0, wy = 0, ww = getRoot()->getWidth(), wh = getRoot()->getHeight();
	unsigned long n = 0;
	unsigned char* d = getProp(rootw, A("_NET_WORKAREA"), XA_CARDINAL, &n);
	if (d && n >= 4) {
		unsigned long* a = (unsigned long*)d;
		wx = a[0]; wy = a[1]; ww = a[2]; wh = a[3];
	}
	if (d) XFree(d);
	int cnt = (int)v.size();
	for (int i = 0; i < cnt; i++) {
		Window w = v[i];
		sendWmMessage(w, A("_NET_WM_STATE"), 0, A("_NET_WM_STATE_MAXIMIZED_VERT"), A("_NET_WM_STATE_MAXIMIZED_HORZ"), 2);
		XMapRaised(dpy, w);
		long x, y, cw, ch;
		if (mode == ID_TILEH) {        // untereinander
			cw = ww; ch = wh / cnt; x = wx; y = wy + i * ch;
		} else if (mode == ID_TILEV) { // nebeneinander
			cw = ww / cnt; ch = wh; x = wx + i * cw; y = wy;
		} else {                       // überlappend
			cw = ww * 2 / 3; ch = wh * 2 / 3; x = wx + i * 24; y = wy + i * 24;
		}
		// Gravity statisch, Ränder rechnet der Fenstermanager ab
		sendWmMessage(w, A("_NET_MOVERESIZE_WINDOW"), (1 << 8) | (1 << 9) | (1 << 10) | (1 << 11) | (2 << 12) | 10, x, y, cw, ch);
	}
	XFlush(dpy);
}

long TaskMgr::onCmdWinAction(FXObject*, FXSelector sel, void*) {
	int what = FXSELID(sel);
	std::vector<Window> v = selectedApps();
	switch (what) {
	case ID_BRINGFRONT:
		for (size_t i = 0; i < v.size(); i++) {
			sendWmMessage(v[i], A("_NET_ACTIVE_WINDOW"), 2, CurrentTime, id());
		}
		if (onTop) setOnTop(true);
		break;
	case ID_MINIMIZE:
		for (size_t i = 0; i < v.size(); i++) XIconifyWindow(dpy, v[i], DefaultScreen(dpy));
		XFlush(dpy);
		break;
	case ID_MAXIMIZE:
		for (size_t i = 0; i < v.size(); i++) {
			sendWmMessage(v[i], A("_NET_ACTIVE_WINDOW"), 2, CurrentTime, id());
			sendWmMessage(v[i], A("_NET_WM_STATE"), 1, A("_NET_WM_STATE_MAXIMIZED_VERT"), A("_NET_WM_STATE_MAXIMIZED_HORZ"), 2);
		}
		break;
	case ID_CASCADE:
	case ID_TILEH:
	case ID_TILEV:
		arrangeWindows(what);
		break;
	}
	return 1;
}

long TaskMgr::onCmdGotoProc(FXObject*, FXSelector, void*) {
	std::vector<Window> v = selectedApps();
	if (v.empty()) return 1;
	int pid = windowPid(v[0]);
	tabs->setCurrent(1, TRUE);
	updateMenus();
	refresh();
	if (pid > 0) selectPid(pid);
	return 1;
}

// ---------------------------------------------------------------------------
// Prozesse
// ---------------------------------------------------------------------------
int TaskMgr::selectedPid() {
	FXint cur = procList->getCurrentItem();
	if (cur < 0 || !procList->isItemSelected(cur)) {
		for (FXint k = 0; k < procList->getNumItems(); k++)
			if (procList->isItemSelected(k)) return (int)(FXival)procList->getItemData(k);
		return -1;
	}
	return (int)(FXival)procList->getItemData(cur);
}

void TaskMgr::selectPid(int pid) {
	for (FXint k = 0; k < procList->getNumItems(); k++) {
		if ((int)(FXival)procList->getItemData(k) == pid) {
			procList->killSelection();
			procList->selectItem(k);
			procList->setCurrentItem(k);
			procList->makeItemVisible(k);
			procList->setFocus();
			return;
		}
	}
}

long TaskMgr::onProcHeader(FXObject* sender, FXSelector, void* ptr) {
	if (sender != procList) return 1;
	int idx = (int)(FXival)ptr;
	if (idx < 0 || idx >= (int)visibleCols.size()) return 1;
	int col = visibleCols[idx];
	if (sortCol == col) sortDesc = !sortDesc;
	else { sortCol = col; sortDesc = (col != COL_NAME && col != COL_USER && col != COL_PID); }
	procList->setSortFunc(procSortFunc);
	procList->sortItems();
	return 1;
}

long TaskMgr::onProcListRight(FXObject*, FXSelector, void* ptr) {
	FXEvent* ev = (FXEvent*)ptr;
	FXint idx = procList->getItemAt(ev->win_x, ev->win_y);
	if (idx < 0) return 1;
	procList->killSelection();
	procList->selectItem(idx);
	procList->setCurrentItem(idx);
	int pid = (int)(FXival)procList->getItemData(idx);
	std::map<int, Proc>::iterator it = procs.find(pid);

	FXMenuPane pane(this);
	new FXMenuCommand(&pane, TR("&End Process", "Prozess &beenden"), NULL, this, ID_ENDPROC);
	new FXMenuCommand(&pane, TR("End Process &Tree", "Prozess&struktur beenden"), NULL, this, ID_ENDTREE);
	new FXMenuSeparator(&pane);
	FXMenuPane prio(this);
	FXMenuRadio* r[6];
	r[0] = new FXMenuRadio(&prio, TR("&Realtime", "&Echtzeit"), this, ID_PRIO_RT);
	r[1] = new FXMenuRadio(&prio, TR("&High", "&Hoch"), this, ID_PRIO_HIGH);
	r[2] = new FXMenuRadio(&prio, TR("&AboveNormal", "Höher als n&ormal"), this, ID_PRIO_ABOVE);
	r[3] = new FXMenuRadio(&prio, TR("&Normal", "&Normal"), this, ID_PRIO_NORMAL);
	r[4] = new FXMenuRadio(&prio, TR("&BelowNormal", "Niedrig&er als normal"), this, ID_PRIO_BELOW);
	r[5] = new FXMenuRadio(&prio, TR("&Low", "&Niedrig"), this, ID_PRIO_LOW);
	if (it != procs.end()) {
		const Proc& p = it->second;
		int sel = (p.policy == SCHED_FIFO || p.policy == SCHED_RR || p.nice <= -20) ? 0 :
		          p.nice <= -10 ? 1 : p.nice < 0 ? 2 : p.nice == 0 ? 3 : p.nice < 10 ? 4 : 5;
		r[sel]->setCheck(TRUE);
	}
	FXMenuCascade* pc = new FXMenuCascade(&pane, TR("Set &Priority", "&Priorität festlegen"), NULL, &prio);
	FXMenuCommand* aff = NULL;
	if (ncpu > 1) aff = new FXMenuCommand(&pane, TR("Set &Affinity...", "&Zugehörigkeit festlegen..."), NULL, this, ID_AFFINITY);
	if (pid <= 2) { pc->disable(); if (aff) aff->disable(); }
	pane.create();
	pane.popup(NULL, ev->root_x, ev->root_y);
	getApp()->runModalWhileShown(&pane);
	return 1;
}

long TaskMgr::onProcListKey(FXObject*, FXSelector, void* ptr) {
	FXEvent* ev = (FXEvent*)ptr;
	if (ev->code == KEY_Delete || ev->code == KEY_KP_Delete) {
		handle(this, FXSEL(SEL_COMMAND, ID_ENDPROC), NULL);
		return 1;
	}
	return 0;
}

bool TaskMgr::privileged(const std::vector<std::string>& args) {
	std::vector<std::string> a;
	a.push_back("i2ksudo");
	a.insert(a.end(), args.begin(), args.end());
	sudoAsked = true;
	return runWait(a) == 0;
}

bool TaskMgr::killPid(int pid) {
	if (kill(pid, SIGKILL) == 0) return true;
	if (errno == ESRCH) return true;
	if (errno == EPERM) {
		std::vector<std::string> a;
		a.push_back("kill");
		a.push_back("-9");
		a.push_back(fmt("%d", pid).text());
		return privileged(a);
	}
	return false;
}

bool TaskMgr::endProcess(int pid, bool tree) {
	std::vector<int> victims;
	if (tree) {
		// Kinder zuerst (tiefste Ebene zuerst)
		std::vector<int> todo(1, pid);
		while (!todo.empty()) {
			int p = todo.back();
			todo.pop_back();
			victims.push_back(p);
			for (std::map<int, Proc>::iterator it = procs.begin(); it != procs.end(); ++it)
				if (it->second.ppid == p && it->first > 2) todo.push_back(it->first);
		}
		std::reverse(victims.begin(), victims.end());
	} else {
		victims.push_back(pid);
	}
	// fremde Prozesse in einem einzigen i2ksudo-Aufruf beenden
	std::vector<std::string> foreign;
	bool ok = true;
	for (size_t i = 0; i < victims.size(); i++) {
		if (kill(victims[i], SIGKILL) == 0 || errno == ESRCH) continue;
		if (errno == EPERM) foreign.push_back(fmt("%d", victims[i]).text());
		else ok = false;
	}
	if (!foreign.empty()) {
		std::vector<std::string> a;
		a.push_back("kill");
		a.push_back("-9");
		a.insert(a.end(), foreign.begin(), foreign.end());
		ok = privileged(a) && ok;
	}
	return ok;
}

long TaskMgr::onCmdEndProc(FXObject*, FXSelector sel, void*) {
	int pid = selectedPid();
	if (pid < 0) return 1;
	bool tree = FXSELID(sel) == ID_ENDTREE;
	if (pid <= 2) {
		errorBox(this, TR("Unable to Terminate Process", "Fehler beim Beenden des Prozesses"),
		         TR("This is a critical system process. Task Manager cannot end this process.",
		            "Dies ist ein kritischer Systemprozess. Der Task-Manager kann diesen\nProzess nicht beenden."));
		return 1;
	}
	FXString text = tree ?
		TR("WARNING: Terminating a process tree can cause undesired results including\n"
		   "loss of data and system instability. The processes will not be given the\n"
		   "chance to save their state or data before they are terminated. If this\n"
		   "process tree is running a program, the entire process tree will be terminated.\n"
		   "Are you sure you want to terminate the process tree?",
		   "WARNUNG: Das Beenden einer Prozessstruktur kann unerwünschte Ergebnisse, wie\n"
		   "Datenverlust und Systeminstabilität, zur Folge haben. Die Prozesse haben keine\n"
		   "Gelegenheit, ihren Status oder ihre Daten zu speichern, bevor sie beendet werden.\n"
		   "Sind Sie sicher, dass Sie die Prozessstruktur beenden möchten?") :
		TR("WARNING: Terminating a process can cause undesired results including loss of\n"
		   "data and system instability. The process will not be given the chance to save\n"
		   "its state or data before it is terminated. Are you sure you want to terminate\n"
		   "the process?",
		   "WARNUNG: Das Beenden eines Prozesses kann unerwünschte Ergebnisse, wie\n"
		   "Datenverlust und Systeminstabilität, zur Folge haben. Der Prozess hat keine\n"
		   "Gelegenheit, seinen Status oder seine Daten zu speichern, bevor er beendet wird.\n"
		   "Sind Sie sicher, dass Sie den Prozess beenden möchten?");
	if (!askBox(this, TR("Task Manager Warning", "Task-Manager-Warnung"), text, warnIcon,
	            TR("&Yes", "&Ja"), TR("&No", "&Nein")))
		return 1;
	if (!endProcess(pid, tree)) {
		errorBox(this, TR("Unable to Terminate Process", "Fehler beim Beenden des Prozesses"),
		         TR("The operation could not be completed.\n\nAccess is denied.",
		            "Der Vorgang konnte nicht beendet werden.\n\nZugriff verweigert"));
	}
	usleep(100000);
	refresh();
	return 1;
}

long TaskMgr::onCmdPrio(FXObject*, FXSelector sel, void*) {
	int pid = selectedPid();
	if (pid <= 2) return 1;
	static const int niceFor[6] = { -20, -10, -5, 0, 5, 19 };
	int nv = niceFor[FXSELID(sel) - ID_PRIO_RT];
	if (!askBox(this, TR("Task Manager Warning", "Task-Manager-Warnung"),
	            TR("WARNING: Changing the priority class of this process may cause undesired\n"
	               "results including system instability. Are you sure you want to change the\n"
	               "priority class?",
	               "WARNUNG: Das Ändern der Prioritätsklasse dieses Prozesses kann unerwünschte\n"
	               "Ergebnisse, wie Systeminstabilität, zur Folge haben. Sind Sie sicher, dass\n"
	               "Sie die Prioritätsklasse ändern möchten?"),
	            warnIcon, TR("&Yes", "&Ja"), TR("&No", "&Nein")))
		return 1;
	if (setpriority(PRIO_PROCESS, pid, nv) != 0) {
		std::vector<std::string> a;
		a.push_back("renice");
		a.push_back("-n");
		a.push_back(fmt("%d", nv).text());
		a.push_back("-p");
		a.push_back(fmt("%d", pid).text());
		if (!privileged(a))
			errorBox(this, TR("Unable to Change Priority", "Fehler beim Ändern der Priorität"),
			         TR("The operation could not be completed.\n\nAccess is denied.",
			            "Der Vorgang konnte nicht beendet werden.\n\nZugriff verweigert"));
	}
	refresh();
	return 1;
}

long TaskMgr::onCmdAffinity(FXObject*, FXSelector, void*) {
	int pid = selectedPid();
	if (pid <= 2) return 1;
	cpu_set_t set;
	CPU_ZERO(&set);
	if (sched_getaffinity(pid, sizeof(set), &set) != 0) for (int i = 0; i < ncpu; i++) CPU_SET(i, &set);

	FXDialogBox dlg(this, TR("Processor Affinity", "Prozessorzugehörigkeit"), DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE,
	                0, 0, 0, 0, 12, 12, 12, 12, 0, 10);
	new FXLabel(&dlg, TR("The Processor Affinity setting controls which CPUs the process\nwill be allowed to execute on.",
	                     "Die Einstellung für Prozessorzugehörigkeit legt fest, auf welchen\nCPUs der Prozess ausgeführt werden darf."),
	            NULL, JUSTIFY_LEFT);
	FXMatrix* m = new FXMatrix(&dlg, 4, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 12, 4);
	std::vector<FXCheckButton*> cb;
	for (int i = 0; i < ncpu; i++) {
		FXCheckButton* c = new FXCheckButton(m, fmt("CPU %d", i));
		c->setCheck(CPU_ISSET(i, &set) ? TRUE : FALSE);
		cb.push_back(c);
	}
	FXHorizontalFrame* btns = new FXHorizontalFrame(&dlg, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 0, 0, 6, 0);
	new I2KButton(btns, "OK", NULL, &dlg, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0, 0, 0, 0, 16, 16, 3, 3);
	new I2KButton(btns, TR("Cancel", "Abbrechen"), NULL, &dlg, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | BUTTON_DEFAULT, 0, 0, 0, 0, 16, 16, 3, 3);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;

	CPU_ZERO(&set);
	unsigned long long mask = 0;
	int any = 0;
	for (int i = 0; i < ncpu; i++) if (cb[i]->getCheck()) { CPU_SET(i, &set); if (i < 64) mask |= 1ULL << i; any++; }
	if (!any) {
		errorBox(this, TR("Invalid Option", "Ungültige Option"),
		         TR("The process must have affinity with at least one processor.",
		            "Der Prozess muss mindestens einem Prozessor zugeordnet sein."));
		return 1;
	}
	if (sched_setaffinity(pid, sizeof(set), &set) != 0) {
		std::vector<std::string> a;
		a.push_back("taskset");
		a.push_back("-p");
		a.push_back(fmt("%llx", mask).text());
		a.push_back(fmt("%d", pid).text());
		if (!privileged(a))
			errorBox(this, TR("Unable to Access Process", "Fehler beim Zugriff auf den Prozess"),
			         TR("The operation could not be completed.\n\nAccess is denied.",
			            "Der Vorgang konnte nicht beendet werden.\n\nZugriff verweigert"));
	}
	return 1;
}

long TaskMgr::onCmdSelCols(FXObject*, FXSelector, void*) {
	FXDialogBox dlg(this, TR("Select Columns", "Spalten auswählen"), DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE,
	                0, 0, 0, 0, 12, 12, 12, 12, 0, 10);
	new FXLabel(&dlg, TR("Select the columns that will appear on the Process page\nof the Task Manager.",
	                     "Wählen Sie die Spalten aus, die auf der Registerkarte \"Prozesse\"\ndes Task-Managers angezeigt werden sollen."),
	            NULL, JUSTIFY_LEFT);
	FXMatrix* m = new FXMatrix(&dlg, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 16, 2);
	std::vector<FXCheckButton*> cb(COL_COUNT, (FXCheckButton*)NULL);
	for (int i = 0; i < COL_COUNT; i++) {
		cb[i] = new FXCheckButton(m, TR(columns[i].chooseEn, columns[i].chooseDe));
		cb[i]->setCheck(std::find(visibleCols.begin(), visibleCols.end(), i) != visibleCols.end());
		if (i == COL_NAME) { cb[i]->setCheck(TRUE); cb[i]->disable(); }
	}
	FXHorizontalFrame* btns = new FXHorizontalFrame(&dlg, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 0, 0, 6, 0);
	new I2KButton(btns, "OK", NULL, &dlg, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0, 0, 0, 0, 16, 16, 3, 3);
	new I2KButton(btns, TR("Cancel", "Abbrechen"), NULL, &dlg, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | BUTTON_DEFAULT, 0, 0, 0, 0, 16, 16, 3, 3);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	visibleCols.clear();
	for (int i = 0; i < COL_COUNT; i++) if (i == COL_NAME || cb[i]->getCheck()) visibleCols.push_back(i);
	if (std::find(visibleCols.begin(), visibleCols.end(), sortCol) == visibleCols.end()) sortCol = -1;
	applyColumns();
	refreshProcs();
	return 1;
}

// ---------------------------------------------------------------------------
// Start
// ---------------------------------------------------------------------------

// Läuft schon ein Task-Manager? Dann diesen nach vorne holen. Erkannt
// wird er an der X-Selektion _ICE2K_TASKMGR (gilt auch, wenn sein Fenster
// ausgeblendet ist und nur das Symbol im Infobereich steht).
static bool activateRunning() {
	Window owner = XGetSelectionOwner(dpy, A("_ICE2K_TASKMGR"));
	if (owner == None) return false;
	int pid = windowPid(owner);
	if (pid > 0 && pid != getpid()) kill(pid, SIGUSR1);   // wieder einblenden
	sendWmMessage(owner, A("_NET_ACTIVE_WINDOW"), 2, CurrentTime, 0);
	return true;
}

static TaskMgr* mainWin = NULL;
static volatile sig_atomic_t gotUsr1 = 0;
static void onUsr1(int) { gotUsr1 = 1; }

class Usr1Watch : public FXObject {
	FXDECLARE(Usr1Watch)
public:
	long onCheck(FXObject*, FXSelector, void*) {
		if (gotUsr1) {
			gotUsr1 = 0;
			if (mainWin) mainWin->handle(mainWin, FXSEL(SEL_COMMAND, TaskMgr::ID_RESTORE), NULL);
		}
		FXApp::instance()->addTimeout(this, 1, 200);
		return 1;
	}
};
FXDEFMAP(Usr1Watch) Usr1WatchMap[] = { FXMAPFUNC(SEL_TIMEOUT, 1, Usr1Watch::onCheck) };
FXIMPLEMENT(Usr1Watch, FXObject, Usr1WatchMap, ARRAYNUMBER(Usr1WatchMap))

int main(int argc, char* argv[]) {
	clkTck = sysconf(_SC_CLK_TCK);
	pageKB = sysconf(_SC_PAGESIZE) / 1024;
	ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
	if (ncpu < 1) ncpu = 1;
	signal(SIGCHLD, SIG_DFL);
	signal(SIGUSR1, onUsr1);

	I2KTrayApp app("taskmgr", "ice2k");
	app.init(argc, argv);
	dpy = (Display*)app.getDisplay();
	rootw = DefaultRootWindow(dpy);

	if (activateRunning()) return 0;

	mainWin = new TaskMgr(&app);
	Usr1Watch watch;
	app.create();
	app.addTimeout(&watch, 1, 200);
	return app.run();
}
