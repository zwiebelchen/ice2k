// ---------------------------------------------------------------------
// lanprop.cpp -- "Eigenschaften von LAN-Verbindung", "Eigenschaften von
// Internetprotokoll (TCP/IP)" und "Erweiterte TCP/IP-Einstellungen"
// (IP-Einstellungen, DNS) wie bei Windows 2000.
//
// Unterbau:
// - ifupdown (Debian-Standard, /etc/network/interfaces[.d]) mit dhcpcd:
//   "IP automatisch" = "iface X inet dhcp", sonst "inet static" mit
//   address/gateway/dns-nameservers; weitere Adressen und Gateways als
//   up/down-Zeilen. Eigene DNS-Server bei DHCP über einen Block in
//   /etc/dhcpcd.conf, bei fester Adresse zusätzlich /etc/resolv.conf.
// - NetworkManager, wenn er die Karte verwaltet: nmcli.
// Übernommen wird mit einem einzigen i2ksudo-Aufruf (ifdown, Dateien,
// ifup). Auf einem Domänencontroller (ice2k-dcpromo) wird danach der
// eigene /etc/hosts-Eintrag nachgezogen und samba-ad-dc neu gestartet.
// ---------------------------------------------------------------------
#include "lanprop.h"
#include <fxkeys.h>
#include <FXPNGIcon.h>
#include <string>
#include <vector>
#include <sstream>
#include <fstream>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

static int detectGerman() {
	const char* v = getenv("LC_ALL");
	if (!v || !*v) v = getenv("LC_MESSAGES");
	if (!v || !*v) v = getenv("LANG");
	return v && strncmp(v, "de", 2) == 0;
}
static const int german = detectGerman();
#define TR(en, de) (german ? (de) : (en))

// ---------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------
static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

static std::vector<std::string> words(const std::string& s) {
	std::vector<std::string> v;
	std::istringstream ss(s);
	std::string w;
	while (ss >> w) v.push_back(w);
	return v;
}

static std::string readFile(const std::string& p) {
	std::ifstream in(p.c_str());
	std::stringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

static bool fileExists(const std::string& p) {
	struct stat st;
	return stat(p.c_str(), &st) == 0;
}

static std::string shq(const std::string& s) {
	std::string r = "'";
	for (char c : s) { if (c == '\'') r += "'\\''"; else r += c; }
	return r + "'";
}

static int runCapture(const std::string& cmd, std::string& out) {
	out.clear();
	FILE* f = popen((cmd + " 2>&1").c_str(), "r");
	if (!f) return -1;
	char buf[1024];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
	int st = pclose(f);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static bool parseIp(const std::string& s, unsigned& v) {
	unsigned a, b, c, d;
	char extra;
	if (sscanf(s.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4) return false;
	if (a > 255 || b > 255 || c > 255 || d > 255) return false;
	v = (a << 24) | (b << 16) | (c << 8) | d;
	return true;
}

static std::string fmtIp(unsigned v) {
	char buf[20];
	snprintf(buf, sizeof(buf), "%u.%u.%u.%u", v >> 24, (v >> 16) & 255, (v >> 8) & 255, v & 255);
	return buf;
}

static std::string maskFromPrefix(int p) {
	if (p <= 0) return "0.0.0.0";
	if (p > 32) p = 32;
	return fmtIp(p == 32 ? 0xffffffffu : ~((1u << (32 - p)) - 1));
}

static int prefixFromMask(const std::string& m) {
	unsigned v;
	if (!parseIp(m, v)) return -1;
	int p = 0;
	while (p < 32 && (v & (0x80000000u >> p))) p++;
	// gültig nur, wenn danach keine Einsen mehr kommen
	if (p < 32 && (v << p) != 0) return -1;
	return p;
}

// "a.b.c.d/nn" -> (ip, maske)
static std::pair<std::string, std::string> splitCidr(const std::string& s, const std::string& maskIfNone) {
	size_t sl = s.find('/');
	if (sl == std::string::npos) return { s, maskIfNone };
	return { s.substr(0, sl), maskFromPrefix(atoi(s.c_str() + sl + 1)) };
}

// ---------------------------------------------------------------------
// Konfiguration lesen/schreiben
// ---------------------------------------------------------------------
struct IpConf {
	bool dhcp = true;
	std::vector<std::pair<std::string, std::string>> addrs;   // IP, Maske
	std::vector<std::pair<std::string, std::string>> gws;     // Gateway, Metrik ("" = automatisch)
	bool dnsAuto = true;
	std::vector<std::string> dns;
	std::string suffix;
	bool operator==(const IpConf& o) const {
		return dhcp == o.dhcp && addrs == o.addrs && gws == o.gws && dnsAuto == o.dnsAuto && dns == o.dns && suffix == o.suffix;
	}
};

enum Backend { BK_IFUPDOWN, BK_NM };

struct NetCtx {
	std::string ifname;
	Backend bk = BK_IFUPDOWN;
	std::string ifFile;      // Datei mit dem iface-Abschnitt ("" = keiner)
	std::string nmCon;       // NetworkManager-Verbindung
};

static const char* DHCPCD_CONF = "/etc/dhcpcd.conf";

static bool isTopKeyword(const std::string& t) {
	static const char* kw[] = { "iface", "auto", "allow-", "mapping", "source", "rename", "no-auto-down", "no-scripts" };
	for (auto k : kw) if (t.compare(0, strlen(k), k) == 0) return true;
	return false;
}

static std::vector<std::string> interfaceFiles() {
	std::vector<std::string> v = { "/etc/network/interfaces" };
	DIR* d = opendir("/etc/network/interfaces.d");
	if (d) {
		std::vector<std::string> n;
		while (dirent* e = readdir(d)) if (e->d_name[0] != '.') n.push_back(std::string("/etc/network/interfaces.d/") + e->d_name);
		closedir(d);
		std::sort(n.begin(), n.end());
		v.insert(v.end(), n.begin(), n.end());
	}
	return v;
}

// Zeilen des iface-Abschnitts für ifname (ohne die iface-Zeile selbst)
static bool findStanza(const std::string& file, const std::string& ifname, std::string& method, std::vector<std::string>& body) {
	std::istringstream ss(readFile(file));
	std::string l;
	bool in = false, found = false;
	while (std::getline(ss, l)) {
		std::string t = trim(l);
		if (isTopKeyword(t)) {
			in = false;
			std::vector<std::string> w = words(t);
			if (w.size() >= 4 && w[0] == "iface" && w[1] == ifname && w[2] == "inet") {
				in = found = true;
				method = w[3];
				body.clear();
			}
			continue;
		}
		if (in && !t.empty() && t[0] != '#') body.push_back(t);
	}
	return found;
}

static std::string dhcpcdBlockBegin(const std::string& ifn) { return "# ice2k-ncpa " + ifn + " begin"; }
static std::string dhcpcdBlockEnd(const std::string& ifn) { return "# ice2k-ncpa " + ifn + " end"; }

static IpConf readConf(NetCtx& ctx) {
	IpConf c;
	// NetworkManager?
	std::string out;
	if (runCapture("nmcli -t -g GENERAL.CONNECTION device show " + shq(ctx.ifname), out) == 0 && !trim(out).empty()) {
		ctx.bk = BK_NM;
		ctx.nmCon = trim(out);
		std::string q;
		runCapture("nmcli -g ipv4.method,ipv4.addresses,ipv4.gateway,ipv4.dns,ipv4.ignore-auto-dns,ipv4.dns-search,ipv4.route-metric connection show " + shq(ctx.nmCon), q);
		std::vector<std::string> f;
		std::istringstream ss(q);
		std::string l;
		while (std::getline(ss, l)) f.push_back(trim(l));
		f.resize(7);
		c.dhcp = f[0] != "manual";
		std::istringstream as(f[1]);
		while (std::getline(as, l, ',')) if (!trim(l).empty()) c.addrs.push_back(splitCidr(trim(l), "255.255.255.0"));
		if (!f[2].empty()) c.gws.push_back({ f[2], (f[6].empty() || f[6] == "-1") ? "" : f[6] });
		std::istringstream ds(f[3]);
		while (std::getline(ds, l, ',')) if (!trim(l).empty()) c.dns.push_back(trim(l));
		c.dnsAuto = !(f[4] == "yes" && !c.dns.empty());
		if (c.dnsAuto) c.dns.clear();
		c.suffix = f[5].substr(0, f[5].find(','));
		return c;
	}

	ctx.bk = BK_IFUPDOWN;
	std::string method;
	std::vector<std::string> body;
	for (auto& file : interfaceFiles())
		if (findStanza(file, ctx.ifname, method, body)) { ctx.ifFile = file; break; }
	c.dhcp = ctx.ifFile.empty() || method != "static";
	std::string firstMask = "255.255.255.0";
	for (auto& t : body) {
		std::vector<std::string> w = words(t);
		if (w.size() < 2) continue;
		if (w[0] == "netmask") firstMask = w[1];
	}
	for (auto& t : body) {
		std::vector<std::string> w = words(t);
		if (w.size() < 2) continue;
		if (w[0] == "address" && !c.dhcp) c.addrs.insert(c.addrs.begin(), splitCidr(w[1], firstMask));
		else if (w[0] == "gateway" && !c.dhcp) c.gws.insert(c.gws.begin(), { w[1], "" });
		else if (w[0] == "metric" && !c.gws.empty()) c.gws[0].second = w[1];
		else if (w[0] == "dns-nameservers") { c.dns.assign(w.begin() + 1, w.end()); c.dnsAuto = false; }
		else if (w[0] == "dns-search") c.suffix = w[1];
		// weitere Adressen/Gateways (von uns geschrieben)
		else if (w[0] == "up" && w.size() >= 6 && w[1] == "ip" && w[2] == "addr" && w[3] == "add") c.addrs.push_back(splitCidr(w[4], "255.255.255.0"));
		else if (w[0] == "up" && w.size() >= 7 && w[1] == "ip" && w[2] == "route" && w[3] == "add" && w[4] == "default" && w[5] == "via") {
			std::string metric;
			for (size_t i = 6; i + 1 < w.size(); i++) if (w[i] == "metric") metric = w[i + 1];
			c.gws.push_back({ w[6], metric });
		}
	}
	if (c.dhcp) {
		// eigene DNS-Server bei DHCP: Block in /etc/dhcpcd.conf
		std::istringstream ss(readFile(DHCPCD_CONF));
		std::string l;
		bool in = false;
		while (std::getline(ss, l)) {
			std::string t = trim(l);
			if (t == dhcpcdBlockBegin(ctx.ifname)) { in = true; continue; }
			if (t == dhcpcdBlockEnd(ctx.ifname)) { in = false; continue; }
			if (!in) continue;
			if (t.compare(0, 27, "static domain_name_servers=") == 0) { c.dns = words(t.substr(27)); c.dnsAuto = c.dns.empty(); }
			if (t.compare(0, 21, "static domain_search=") == 0) c.suffix = trim(t.substr(21));
		}
	} else {
		// feste Adresse: ohne Eintrag im Abschnitt gilt die resolv.conf
		c.dnsAuto = false;
		if (c.dns.empty()) {
			std::istringstream ss(readFile("/etc/resolv.conf"));
			std::string l;
			while (std::getline(ss, l)) {
				std::vector<std::string> w = words(l);
				if (w.size() >= 2 && w[0] == "nameserver") c.dns.push_back(w[1]);
				if (w.size() >= 2 && w[0] == "search" && c.suffix.empty()) c.suffix = w[1];
			}
		}
	}
	return c;
}

static std::string buildStanza(const std::string& ifn, const IpConf& c, const std::vector<std::string>& keep) {
	std::string s = "iface " + ifn + " inet " + std::string(c.dhcp ? "dhcp" : "static") + "\n";
	if (!c.dhcp) {
		for (size_t i = 0; i < c.addrs.size(); i++) {
			std::string cidr = c.addrs[i].first + "/" + std::to_string(prefixFromMask(c.addrs[i].second));
			if (i == 0) s += "\taddress " + cidr + "\n";
			else s += "\tup ip addr add " + cidr + " dev " + ifn + "\n\tdown ip addr del " + cidr + " dev " + ifn + "\n";
		}
		for (size_t i = 0; i < c.gws.size(); i++) {
			if (i == 0) {
				s += "\tgateway " + c.gws[0].first + "\n";
				if (!c.gws[0].second.empty()) s += "\tmetric " + c.gws[0].second + "\n";
			} else {
				std::string m = c.gws[i].second.empty() ? std::to_string(10 + i) : c.gws[i].second;
				s += "\tup ip route add default via " + c.gws[i].first + " dev " + ifn + " metric " + m + "\n";
				s += "\tdown ip route del default via " + c.gws[i].first + " dev " + ifn + " metric " + m + "\n";
			}
		}
		if (!c.dns.empty()) {
			s += "\tdns-nameservers";
			for (auto& d : c.dns) s += " " + d;
			s += "\n";
		}
		if (!c.suffix.empty()) s += "\tdns-search " + c.suffix + "\n";
	}
	for (auto& k : keep) s += "\t" + k + "\n";
	return s;
}

// Ersetzt (oder ergänzt) den iface-Abschnitt; nicht von uns verwaltete
// Optionen (mtu, hwaddress, pre-up ...) bleiben erhalten.
static std::string rewriteInterfaces(const std::string& content, const std::string& ifn, const IpConf& c, bool& found) {
	static const char* managed[] = { "address", "netmask", "gateway", "metric", "dns-nameservers", "dns-search", "broadcast", "network" };
	std::istringstream ss(content);
	std::string l, out;
	std::vector<std::string> lines;
	while (std::getline(ss, l)) lines.push_back(l);
	found = false;
	for (size_t i = 0; i < lines.size(); i++) {
		std::string t = trim(lines[i]);
		std::vector<std::string> w = words(t);
		if (w.size() >= 4 && w[0] == "iface" && w[1] == ifn && w[2] == "inet") {
			found = true;
			std::vector<std::string> keep;
			size_t j = i + 1;
			for (; j < lines.size(); j++) {
				std::string tj = trim(lines[j]);
				if (isTopKeyword(tj)) break;
				if (tj.empty() || tj[0] == '#') continue;
				std::vector<std::string> wj = words(tj);
				bool isManaged = false;
				for (auto m : managed) if (wj[0] == m) isManaged = true;
				if ((wj[0] == "up" || wj[0] == "down") && wj.size() >= 4 && wj[1] == "ip" &&
				    ((wj[2] == "addr" && (wj[3] == "add" || wj[3] == "del")) ||
				     (wj[2] == "route" && (wj[3] == "add" || wj[3] == "del") && wj.size() >= 5 && wj[4] == "default")))
					isManaged = true;
				if (!isManaged) keep.push_back(tj);
			}
			out += buildStanza(ifn, c, keep);
			if (j < lines.size()) out += "\n";
			i = j - 1;
			continue;
		}
		out += lines[i] + "\n";
	}
	if (!found) out += "\nallow-hotplug " + ifn + "\n" + buildStanza(ifn, c, {});
	return out;
}

static std::string rewriteDhcpcd(const std::string& content, const std::string& ifn, const IpConf& c) {
	std::istringstream ss(content);
	std::string l, out;
	bool in = false;
	while (std::getline(ss, l)) {
		std::string t = trim(l);
		if (t == dhcpcdBlockBegin(ifn)) { in = true; continue; }
		if (t == dhcpcdBlockEnd(ifn)) { in = false; continue; }
		if (!in) out += l + "\n";
	}
	if (c.dhcp && (!c.dnsAuto || !c.suffix.empty())) {
		out += dhcpcdBlockBegin(ifn) + " (von \"Eigenschaften von LAN-Verbindung\" verwaltet)\n";
		out += "interface " + ifn + "\n";
		if (!c.dnsAuto && !c.dns.empty()) {
			out += "static domain_name_servers=";
			for (size_t i = 0; i < c.dns.size(); i++) out += (i ? " " : "") + c.dns[i];
			out += "\n";
		}
		if (!c.suffix.empty()) out += "static domain_search=" + c.suffix + "\n";
		out += dhcpcdBlockEnd(ifn) + "\n";
	}
	return out;
}

static bool writeTemp(const std::string& content, std::string& path) {
	char tmpl[] = "/tmp/ice2k-ncpa-XXXXXX";
	int fd = mkstemp(tmpl);
	if (fd < 0) return false;
	FILE* f = fdopen(fd, "w");
	fwrite(content.data(), 1, content.size(), f);
	fclose(f);
	path = tmpl;
	return true;
}

// Übernimmt die Einstellungen mit einem einzigen Root-Aufruf.
static bool applyConf(const NetCtx& ctx, const IpConf& c, std::string& log) {
	std::string script = "#!/bin/sh\n# ice2k: Eigenschaften von LAN-Verbindung uebernehmen\n";
	std::vector<std::string> temps;
	auto tmpFile = [&](const std::string& content) {
		std::string p;
		writeTemp(content, p);
		temps.push_back(p);
		return p;
	};
	const std::string& ifn = ctx.ifname;
	if (ctx.bk == BK_NM) {
		std::string args;
		if (c.dhcp) {
			args = "ipv4.method auto ipv4.addresses '' ipv4.gateway ''";
		} else {
			std::string a;
			for (auto& x : c.addrs) a += (a.empty() ? "" : ",") + x.first + "/" + std::to_string(prefixFromMask(x.second));
			args = "ipv4.method manual ipv4.addresses " + shq(a) + " ipv4.gateway " + shq(c.gws.empty() ? "" : c.gws[0].first);
		}
		std::string d;
		for (auto& x : c.dns) d += (d.empty() ? "" : ",") + x;
		args += " ipv4.dns " + shq(c.dnsAuto ? "" : d) + " ipv4.ignore-auto-dns " + std::string(c.dnsAuto ? "no" : "yes");
		args += " ipv4.dns-search " + shq(c.suffix);
		args += " ipv4.route-metric " + shq(c.gws.empty() || c.gws[0].second.empty() ? "-1" : c.gws[0].second);
		script += "nmcli connection modify " + shq(ctx.nmCon) + " " + args + " || exit 1\n";
		script += "nmcli connection up " + shq(ctx.nmCon) + " || exit 1\n";
	} else {
		bool found = false;
		std::string target = ctx.ifFile.empty() ? "/etc/network/interfaces" : ctx.ifFile;
		std::string ifc = rewriteInterfaces(readFile(target), ifn, c, found);
		std::string dh = rewriteDhcpcd(readFile(DHCPCD_CONF), ifn, c);
		// Erst mit der alten Konfiguration herunterfahren
		script += "ifdown " + shq(ifn) + " 2>&1\n";
		script += "cp " + shq(tmpFile(ifc)) + " " + shq(target) + " && chmod 644 " + shq(target) + " || exit 1\n";
		if (fileExists(DHCPCD_CONF) || dh.find("ice2k-ncpa") != std::string::npos)
			script += "cp " + shq(tmpFile(dh)) + " " + std::string(DHCPCD_CONF) + " && chmod 644 " + DHCPCD_CONF + "\n";
		if (!c.dhcp && !c.dns.empty()) {
			// Ohne DHCP schreibt niemand die resolv.conf -- selbst setzen
			// (nicht, wenn resolvconf/systemd-resolved sie verwalten)
			std::string rc = "# von \"Eigenschaften von LAN-Verbindung\" (ice2k) gesetzt\n";
			if (!c.suffix.empty()) rc += "search " + c.suffix + "\n";
			for (auto& d : c.dns) rc += "nameserver " + d + "\n";
			script += "[ -L /etc/resolv.conf ] || cp " + shq(tmpFile(rc)) + " /etc/resolv.conf\n";
		}
		script += "ifup " + shq(ifn) + " 2>&1 || exit 2\n";
	}
	// Domänencontroller (ice2k-dcpromo): eigene Adresse in /etc/hosts
	// nachziehen und Samba neu starten -- es bindet an die Adressen beim Start.
	script += "for w in /usr/lib/ice2k/ice2k-wait-own-ip /usr/local/lib/ice2k/ice2k-wait-own-ip; do\n"
	          "\tif [ -x \"$w\" ] && systemctl is-active --quiet samba-ad-dc; then\n"
	          "\t\t\"$w\"; systemctl restart samba-ad-dc; break\n"
	          "\tfi\n"
	          "done\n"
	          "exit 0\n";
	std::string sp = tmpFile(script);
	// Zum Testen: nur ausgeben, was als root liefe
	if (getenv("ICE2K_NCPA_DRYRUN")) {
		printf("%s", script.c_str());
		for (auto& t : temps) if (t != sp) printf("----- %s\n%s", t.c_str(), readFile(t).c_str());
		fflush(stdout);
		for (auto& t : temps) unlink(t.c_str());
		return true;
	}
	int rc = runCapture("i2ksudo sh " + shq(sp), log);
	for (auto& t : temps) unlink(t.c_str());
	return rc == 0;
}

// ---------------------------------------------------------------------
// IP-Eingabefeld (vier Felder mit Punkten, wie das IP-Steuerelement)
// ---------------------------------------------------------------------
class IPField : public FXHorizontalFrame {
	FXDECLARE(IPField)
protected:
	IPField() {}
	FXTextField* oct[4];
	FXLabel* dots[3];
public:
	enum { ID_OCT = FXHorizontalFrame::ID_LAST, ID_LAST = ID_OCT + 4 };
	IPField(FXComposite* p, FXuint opts = 0) : FXHorizontalFrame(p, opts | FRAME_SUNKEN | FRAME_THICK, 0,0,0,0, 2,2,1,1, 0,0) {
		setBackColor(getApp()->getBackColor());
		for (int i = 0; i < 4; i++) {
			oct[i] = new FXTextField(this, 3, this, ID_OCT + i, TEXTFIELD_INTEGER | TEXTFIELD_LIMITED | JUSTIFY_CENTER_X, 0,0,0,0, 2,2,0,0);
			oct[i]->setBackColor(getApp()->getBackColor());
			if (i < 3) {
				dots[i] = new FXLabel(this, ".", NULL, LAYOUT_CENTER_Y, 0,0,0,0, 0,0,0,0);
				dots[i]->setBackColor(getApp()->getBackColor());
			}
		}
	}
	std::string get() const {
		std::string r;
		bool any = false;
		for (int i = 0; i < 4; i++) {
			std::string t = trim(oct[i]->getText().text());
			if (!t.empty()) any = true;
			r += (i ? "." : "") + (t.empty() ? std::string("0") : t);
		}
		return any ? r : "";
	}
	void set(const std::string& ip) {
		unsigned v;
		if (!parseIp(ip, v)) { for (int i = 0; i < 4; i++) oct[i]->setText(""); return; }
		for (int i = 0; i < 4; i++) oct[i]->setText(FXStringVal((FXint)((v >> (24 - 8 * i)) & 255)));
	}
	bool isEmpty() const { return get().empty(); }
	// nicht setFocus() überschreiben: FOX ruft das beim Fokussieren eines
	// Kindes auch für die Eltern auf (Endlosrekursion)
	void focusFirst() { oct[0]->setFocus(); oct[0]->selectAll(); }
	void setEnabled(bool on) {
		FXColor bg = on ? getApp()->getBackColor() : getApp()->getBaseColor();
		setBackColor(bg);
		for (int i = 0; i < 4; i++) {
			if (on) oct[i]->enable(); else oct[i]->disable();
			oct[i]->setBackColor(bg);
			if (i < 3) dots[i]->setBackColor(bg);
		}
	}
	long onKey(FXObject* s, FXSelector sel, void* ptr) {
		int i = FXSELID(sel) - ID_OCT;
		FXEvent* ev = (FXEvent*)ptr;
		if ((ev->code == KEY_period || ev->code == KEY_KP_Decimal) && i < 3) {
			if (!oct[i]->getText().empty()) { oct[i + 1]->setFocus(); oct[i + 1]->selectAll(); }
			return 1;
		}
		if (ev->code == KEY_BackSpace && i > 0 && oct[i]->getCursorPos() == 0 && !oct[i]->isPosSelected(0)) {
			oct[i - 1]->setFocus();
			oct[i - 1]->setCursorPos(oct[i - 1]->getText().length());
			return 1;
		}
		return 0;
	}
	long onChanged(FXObject*, FXSelector sel, void*) {
		int i = FXSELID(sel) - ID_OCT;
		FXString t = oct[i]->getText();
		if (t.length() > 0 && FXIntVal(t) > 255) oct[i]->setText("255");
		if (t.length() == 3 && i < 3 && oct[i]->getCursorPos() == 3) { oct[i + 1]->setFocus(); oct[i + 1]->selectAll(); }
		return 1;
	}
};
FXDEFMAP(IPField) IPFieldMap[] = {
	FXMAPFUNCS(SEL_KEYPRESS, IPField::ID_OCT, IPField::ID_OCT + 3, IPField::onKey),
	FXMAPFUNCS(SEL_CHANGED, IPField::ID_OCT, IPField::ID_OCT + 3, IPField::onChanged),
};
FXIMPLEMENT(IPField, FXHorizontalFrame, IPFieldMap, ARRAYNUMBER(IPFieldMap))

// ---------------------------------------------------------------------
// Meldungen
// ---------------------------------------------------------------------
static void errorBox(FXWindow* owner, const char* title, const std::string& text) {
	FXMessageBox::error(owner, MBOX_OK, title, "%s", text.c_str());
}

static std::string themeIcon16(const std::string& name) {
	const char* home = getenv("HOME");
	static const char* cats[] = { "devices", "places", "status", "apps", "categories", "mimes" };
	std::string bases[] = { std::string(home ? home : "") + "/.icons/SE98", "/usr/share/icons/SE98" };
	for (auto& b : bases)
		for (auto c : cats) {
			std::string p = b + "/" + c + "/16/" + name + ".png";
			if (fileExists(p)) return p;
		}
	return "";
}

static FXIcon* loadIcon16(FXApp* a, const std::string& name) {
	std::string p = themeIcon16(name);
	if (p.empty()) return NULL;
	FXFileStream fs;
	if (!fs.open(p.c_str(), FXStreamLoad)) return NULL;
	FXPNGIcon* ic = new FXPNGIcon(a, NULL, 0, IMAGE_KEEP);
	if (!ic->loadPixels(fs)) { delete ic; return NULL; }
	if (ic->getWidth() != 16) ic->scale(16, 16);
	return ic;
}

// Kästchen mit Haken + Komponentensymbol nebeneinander (Liste der
// Komponenten wie im Original)
static FXIcon* checkedIcon(FXApp* a, FXIcon* comp, bool checked) {
	const int W = 34, H = 16;
	FXColor* d;
	FXMALLOC(&d, FXColor, W * H);
	for (int i = 0; i < W * H; i++) d[i] = 0;   // durchsichtig
	auto px = [&](int x, int y, FXColor c) { if (x >= 0 && y >= 0 && x < W && y < H) d[y * W + x] = c; };
	int bx = 1, by = 1, s = 13;
	for (int x = 0; x < s; x++) for (int y = 0; y < s; y++) px(bx + x, by + y, FXRGB(255, 255, 255));
	for (int i = 0; i < s; i++) {
		px(bx + i, by, FXRGB(128, 128, 128)); px(bx, by + i, FXRGB(128, 128, 128));
		px(bx + i, by + s - 1, FXRGB(255, 255, 255)); px(bx + s - 1, by + i, FXRGB(255, 255, 255));
	}
	for (int i = 1; i < s - 1; i++) {
		px(bx + i, by + 1, FXRGB(64, 64, 64)); px(bx + 1, by + i, FXRGB(64, 64, 64));
		px(bx + i, by + s - 2, FXRGB(212, 208, 200)); px(bx + s - 2, by + i, FXRGB(212, 208, 200));
	}
	if (checked) {
		static const int cy[7] = { 6, 7, 8, 7, 6, 5, 4 };
		for (int k = 0; k < 7; k++)
			for (int t = 0; t < 3; t++) px(bx + 3 + k, by + cy[k] - 2 + t, FXRGB(0, 0, 0));
	}
	if (comp) {
		for (int y = 0; y < 16; y++)
			for (int x = 0; x < 16; x++) {
				FXColor c = comp->getPixel(x, y);
				if (FXALPHAVAL(c) >= 128) px(17 + x, y, c | FXRGBA(0, 0, 0, 255));
			}
	}
	return new FXIcon(a, d, 0, IMAGE_OWNED, W, H);
}

// ---------------------------------------------------------------------
// Kleine Eingabedialoge (Erweitert: Hinzufügen/Bearbeiten)
// ---------------------------------------------------------------------
// Zwei IP-Felder (Adresse + Maske), Gateway + Metrik oder ein DNS-Server
static bool editDialog(FXWindow* owner, const char* title, const char* l1, std::string& v1,
                       const char* l2, std::string& v2, bool v2IsIp, const char* autoLabel = NULL) {
	FXDialogBox dlg(owner, title, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 12,12,12,12, 0,10);
	FXMatrix* m = new FXMatrix(&dlg, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,6);
	new FXLabel(m, l1, NULL, LAYOUT_CENTER_Y);
	IPField* f1 = new IPField(m);
	f1->set(v1);
	IPField* f2 = NULL;
	FXTextField* t2 = NULL;
	FXCheckButton* autoChk = NULL;
	if (autoLabel) {
		new FXFrame(m, FRAME_NONE, 0,0,0,0);
		autoChk = new FXCheckButton(m, autoLabel);
		autoChk->setCheck(v2.empty());
	}
	if (l2) {
		new FXLabel(m, l2, NULL, LAYOUT_CENTER_Y);
		if (v2IsIp) { f2 = new IPField(m); f2->set(v2); }
		else { t2 = new FXTextField(m, 6, NULL, 0, TEXTFIELD_NORMAL | TEXTFIELD_INTEGER); t2->setText(v2.c_str()); }
	}
	FXHorizontalFrame* b = new FXHorizontalFrame(&dlg, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
	new FXButton(b, TR("&Add", "&Hinzufügen"), NULL, &dlg, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 12,12,3,3);
	new FXButton(b, TR("Cancel", "Abbrechen"), NULL, &dlg, FXDialogBox::ID_CANCEL, BUTTON_NORMAL, 0,0,0,0, 12,12,3,3);
	while (dlg.execute(PLACEMENT_OWNER)) {
		std::string n1 = f1->get();
		unsigned tmp;
		if (!parseIp(n1, tmp)) { errorBox(&dlg, "TCP/IP", TR("Please enter a valid IP address.", "Geben Sie eine gültige IP-Adresse ein.")); continue; }
		std::string n2;
		if (f2) {
			n2 = f2->get();
			if (prefixFromMask(n2) <= 0) { errorBox(&dlg, "TCP/IP", TR("The subnet mask is invalid.", "Die Subnetzmaske ist ungültig.")); continue; }
		} else if (t2) {
			n2 = (autoChk && autoChk->getCheck()) ? "" : trim(t2->getText().text());
		}
		v1 = n1;
		v2 = n2;
		return true;
	}
	return false;
}

// ---------------------------------------------------------------------
// Erweiterte TCP/IP-Einstellungen (IP-Einstellungen, DNS)
// ---------------------------------------------------------------------
class AdvancedDialog : public FXDialogBox {
	FXDECLARE(AdvancedDialog)
protected:
	AdvancedDialog() {}
public:
	enum { ID_ADDR_ADD = FXDialogBox::ID_LAST, ID_ADDR_EDIT, ID_ADDR_DEL, ID_GW_ADD, ID_GW_EDIT, ID_GW_DEL,
	       ID_DNS_ADD, ID_DNS_EDIT, ID_DNS_DEL, ID_DNS_UP, ID_DNS_DOWN, ID_OK };
	IpConf conf;
	FXIconList* addrList = NULL;
	FXIconList* gwList = NULL;
	FXList* dnsList = NULL;
	FXTextField* suffixField = NULL;

	AdvancedDialog(FXWindow* owner, const IpConf& c) : FXDialogBox(owner, TR("Advanced TCP/IP Settings", "Erweiterte TCP/IP-Einstellungen"),
			DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 8,8,8,8, 0,8), conf(c) {
		FXVerticalFrame* mainv = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,8);
		FXTabBook* tb = new FXTabBook(mainv, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		// --- IP-Einstellungen
		new FXTabItem(tb, TR("IP Settings", "IP-Einstellungen"), NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,1,2);
		FXVerticalFrame* p1 = new FXVerticalFrame(tb, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,8);
		FXGroupBox* g1 = new FXGroupBox(p1, TR("IP addresses", "IP-Adressen"), GROUPBOX_NORMAL | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,4,8);
		FXHorizontalFrame* lf1 = new FXHorizontalFrame(g1, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,90, 0,0,0,0);
		addrList = new FXIconList(lf1, NULL, 0, ICONLIST_DETAILED | ICONLIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		addrList->appendHeader(TR("IP address", "IP-Adresse"), NULL, 145);
		addrList->appendHeader(TR("Subnet mask", "Subnetzmaske"), NULL, 145);
		FXHorizontalFrame* b1 = new FXHorizontalFrame(g1, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		addrBtns[0] = new FXButton(b1, TR("&Add...", "&Hinzufügen..."), NULL, this, ID_ADDR_ADD, BUTTON_NORMAL, 0,0,0,0, 8,8,2,2);
		addrBtns[1] = new FXButton(b1, TR("&Edit...", "&Bearbeiten..."), NULL, this, ID_ADDR_EDIT, BUTTON_NORMAL, 0,0,0,0, 8,8,2,2);
		addrBtns[2] = new FXButton(b1, TR("Remo&ve", "&Entfernen"), NULL, this, ID_ADDR_DEL, BUTTON_NORMAL, 0,0,0,0, 8,8,2,2);
		FXGroupBox* g2 = new FXGroupBox(p1, TR("Default gateways:", "Standardgateways:"), GROUPBOX_NORMAL | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,4,8);
		FXHorizontalFrame* lf2 = new FXHorizontalFrame(g2, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,90, 0,0,0,0);
		gwList = new FXIconList(lf2, NULL, 0, ICONLIST_DETAILED | ICONLIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		gwList->appendHeader("Gateway", NULL, 145);
		gwList->appendHeader(TR("Metric", "Metrik"), NULL, 145);
		FXHorizontalFrame* b2 = new FXHorizontalFrame(g2, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		gwBtns[0] = new FXButton(b2, TR("A&dd...", "Hin&zufügen..."), NULL, this, ID_GW_ADD, BUTTON_NORMAL, 0,0,0,0, 8,8,2,2);
		gwBtns[1] = new FXButton(b2, TR("Ed&it...", "Bearbe&iten..."), NULL, this, ID_GW_EDIT, BUTTON_NORMAL, 0,0,0,0, 8,8,2,2);
		gwBtns[2] = new FXButton(b2, TR("Remove", "Entfernen"), NULL, this, ID_GW_DEL, BUTTON_NORMAL, 0,0,0,0, 8,8,2,2);

		// --- DNS
		new FXTabItem(tb, "DNS", NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,1,2);
		FXVerticalFrame* p2 = new FXVerticalFrame(tb, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6);
		new FXLabel(p2, TR("DNS server addresses, in order of use:", "DNS-Serveradressen in Verwendungsreihenfolge:"), NULL, JUSTIFY_LEFT);
		FXHorizontalFrame* row = new FXHorizontalFrame(p2, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
		FXHorizontalFrame* lf3 = new FXHorizontalFrame(row, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,90, 0,0,0,0);
		dnsList = new FXList(lf3, NULL, 0, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		FXVerticalFrame* ud = new FXVerticalFrame(row, LAYOUT_CENTER_Y, 0,0,0,0, 0,0,0,0, 0,4);
		dnsBtns[3] = new FXButton(ud, "\xE2\x86\x91", NULL, this, ID_DNS_UP, BUTTON_NORMAL, 0,0,0,0, 6,6,2,2);
		dnsBtns[4] = new FXButton(ud, "\xE2\x86\x93", NULL, this, ID_DNS_DOWN, BUTTON_NORMAL, 0,0,0,0, 6,6,2,2);
		FXHorizontalFrame* b3 = new FXHorizontalFrame(p2, LAYOUT_CENTER_X | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		dnsBtns[0] = new FXButton(b3, TR("&Add...", "&Hinzufügen..."), NULL, this, ID_DNS_ADD, BUTTON_NORMAL, 0,0,0,0, 8,8,2,2);
		dnsBtns[1] = new FXButton(b3, TR("&Edit...", "&Bearbeiten..."), NULL, this, ID_DNS_EDIT, BUTTON_NORMAL, 0,0,0,0, 8,8,2,2);
		dnsBtns[2] = new FXButton(b3, TR("Remo&ve", "&Entfernen"), NULL, this, ID_DNS_DEL, BUTTON_NORMAL, 0,0,0,0, 8,8,2,2);
		FXHorizontalFrame* sr = new FXHorizontalFrame(p2, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0, 8,0);
		new FXLabel(sr, TR("DNS suffix for this connection:", "DNS-Suffix für diese Verbindung:"), NULL, LAYOUT_CENTER_Y);
		suffixField = new FXTextField(sr, 24, NULL, 0, TEXTFIELD_NORMAL | LAYOUT_FILL_X);
		suffixField->setText(conf.suffix.c_str());

		FXHorizontalFrame* b = new FXHorizontalFrame(mainv, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		new FXButton(b, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 16,16,3,3);
		new FXButton(b, TR("Cancel", "Abbrechen"), NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL, 0,0,0,0, 16,16,3,3);
		fill();
	}
	FXButton* addrBtns[3];
	FXButton* gwBtns[3];
	FXButton* dnsBtns[5];

	void fill() {
		addrList->clearItems();
		gwList->clearItems();
		dnsList->clearItems();
		if (conf.dhcp) {
			addrList->appendItem(TR("DHCP Enabled", "DHCP aktiviert"));
		} else {
			for (auto& a : conf.addrs) addrList->appendItem((a.first + "\t" + a.second).c_str());
			for (auto& g : conf.gws) gwList->appendItem((g.first + "\t" + (g.second.empty() ? std::string(TR("Automatic", "Automatisch")) : g.second)).c_str());
		}
		for (auto& d : conf.dns) dnsList->appendItem(d.c_str());
		for (int i = 0; i < 3; i++) {
			if (conf.dhcp) { addrBtns[i]->disable(); gwBtns[i]->disable(); }
			else { addrBtns[i]->enable(); gwBtns[i]->enable(); }
		}
		// Bei automatischem DNS sind die Server nicht änderbar (wie im Original)
		for (int i = 0; i < 5; i++) { if (conf.dnsAuto) dnsBtns[i]->disable(); else dnsBtns[i]->enable(); }
	}

	long onCmd(FXObject*, FXSelector sel, void*) {
		int id = FXSELID(sel);
		if (id == ID_ADDR_ADD || id == ID_ADDR_EDIT) {
			int cur = addrList->getCurrentItem();
			if (id == ID_ADDR_EDIT && (cur < 0 || cur >= (int)conf.addrs.size())) return 1;
			std::string ip = id == ID_ADDR_EDIT ? conf.addrs[cur].first : "", mask = id == ID_ADDR_EDIT ? conf.addrs[cur].second : "";
			if (editDialog(this, TR("TCP/IP Address", "TCP/IP-Adresse"), TR("IP address:", "IP-Adresse:"), ip,
			               TR("Subnet mask:", "Subnetzmaske:"), mask, true)) {
				if (id == ID_ADDR_ADD) conf.addrs.push_back({ ip, mask }); else conf.addrs[cur] = { ip, mask };
			}
		} else if (id == ID_ADDR_DEL) {
			int cur = addrList->getCurrentItem();
			if (cur >= 0 && cur < (int)conf.addrs.size()) conf.addrs.erase(conf.addrs.begin() + cur);
		} else if (id == ID_GW_ADD || id == ID_GW_EDIT) {
			int cur = gwList->getCurrentItem();
			if (id == ID_GW_EDIT && (cur < 0 || cur >= (int)conf.gws.size())) return 1;
			std::string gw = id == ID_GW_EDIT ? conf.gws[cur].first : "", metric = id == ID_GW_EDIT ? conf.gws[cur].second : "";
			if (editDialog(this, TR("TCP/IP Gateway Address", "TCP/IP-Gatewayadresse"), "Gateway:", gw,
			               TR("Metric:", "Metrik:"), metric, false, TR("Automatic metric", "Automatische Metrik"))) {
				if (id == ID_GW_ADD) conf.gws.push_back({ gw, metric }); else conf.gws[cur] = { gw, metric };
			}
		} else if (id == ID_GW_DEL) {
			int cur = gwList->getCurrentItem();
			if (cur >= 0 && cur < (int)conf.gws.size()) conf.gws.erase(conf.gws.begin() + cur);
		} else if (id == ID_DNS_ADD || id == ID_DNS_EDIT) {
			int cur = dnsList->getCurrentItem();
			if (id == ID_DNS_EDIT && (cur < 0 || cur >= (int)conf.dns.size())) return 1;
			std::string d = id == ID_DNS_EDIT ? conf.dns[cur] : "", dummy;
			if (editDialog(this, TR("TCP/IP DNS Server", "TCP/IP-DNS-Server"), TR("DNS server:", "DNS-Server:"), d, NULL, dummy, false)) {
				if (id == ID_DNS_ADD) conf.dns.push_back(d); else conf.dns[cur] = d;
			}
		} else if (id == ID_DNS_DEL) {
			int cur = dnsList->getCurrentItem();
			if (cur >= 0 && cur < (int)conf.dns.size()) conf.dns.erase(conf.dns.begin() + cur);
		} else if (id == ID_DNS_UP || id == ID_DNS_DOWN) {
			int cur = dnsList->getCurrentItem();
			int to = id == ID_DNS_UP ? cur - 1 : cur + 1;
			if (cur >= 0 && to >= 0 && to < (int)conf.dns.size()) {
				std::swap(conf.dns[cur], conf.dns[to]);
				fill();
				dnsList->setCurrentItem(to);
				dnsList->selectItem(to);
				return 1;
			}
		} else if (id == ID_OK) {
			conf.suffix = trim(suffixField->getText().text());
			handle(this, FXSEL(SEL_COMMAND, FXDialogBox::ID_ACCEPT), NULL);
			return 1;
		}
		fill();
		return 1;
	}
};
FXDEFMAP(AdvancedDialog) AdvancedDialogMap[] = {
	FXMAPFUNCS(SEL_COMMAND, AdvancedDialog::ID_ADDR_ADD, AdvancedDialog::ID_OK, AdvancedDialog::onCmd),
};
FXIMPLEMENT(AdvancedDialog, FXDialogBox, AdvancedDialogMap, ARRAYNUMBER(AdvancedDialogMap))

// ---------------------------------------------------------------------
// Eigenschaften von Internetprotokoll (TCP/IP)
// ---------------------------------------------------------------------
class TcpipDialog : public FXDialogBox {
	FXDECLARE(TcpipDialog)
protected:
	TcpipDialog() {}
public:
	enum { ID_IPAUTO = FXDialogBox::ID_LAST, ID_IPMAN, ID_DNSAUTO, ID_DNSMAN, ID_ADV, ID_OK };
	IpConf conf;
	FXRadioButton *ipAuto, *ipMan, *dnsAuto, *dnsMan;
	IPField *ip, *mask, *gw, *dns1, *dns2;
	FXLabel *lIp, *lMask, *lGw, *lDns1, *lDns2;

	TcpipDialog(FXWindow* owner, const IpConf& c) : FXDialogBox(owner, TR("Internet Protocol (TCP/IP) Properties", "Eigenschaften von Internetprotokoll (TCP/IP)"),
			DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 8,8,8,8, 0,8), conf(c) {
		FXVerticalFrame* mainv = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,8);
		FXTabBook* tb = new FXTabBook(mainv, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXTabItem(tb, TR("General", "Allgemein"), NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,1,2);
		FXVerticalFrame* p = new FXVerticalFrame(tb, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6);
		new FXLabel(p, TR("You can get IP settings assigned automatically if your network supports\nthis capability. Otherwise, you need to ask your network administrator for\nthe appropriate IP settings.",
		                  "IP-Einstellungen können automatisch zugewiesen werden, wenn das\nNetzwerk diese Funktion unterstützt. Wenden Sie sich andernfalls an\nden Netzwerkadministrator, um die geeigneten IP-Einstellungen zu\nbeziehen."), NULL, JUSTIFY_LEFT);
		ipAuto = new FXRadioButton(p, TR("&Obtain an IP address automatically", "IP-Adresse a&utomatisch beziehen"), this, ID_IPAUTO, RADIOBUTTON_NORMAL, 0,0,0,0, 8,2,4,2);
		FXGroupBox* g1 = new FXGroupBox(p, "", FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 8,8,2,8);
		ipMan = new FXRadioButton(g1, TR("U&se the following IP address:", "&Folgende IP-Adresse verwenden:"), this, ID_IPMAN);
		FXMatrix* m1 = new FXMatrix(g1, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 20,4);
		lIp = new FXLabel(m1, TR("&IP address:", "&IP-Adresse:"), NULL, LAYOUT_CENTER_Y | LAYOUT_FILL_COLUMN);
		ip = new IPField(m1, LAYOUT_RIGHT);
		lMask = new FXLabel(m1, TR("S&ubnet mask:", "Su&bnetzmaske:"), NULL, LAYOUT_CENTER_Y | LAYOUT_FILL_COLUMN);
		mask = new IPField(m1, LAYOUT_RIGHT);
		lGw = new FXLabel(m1, TR("&Default gateway:", "&Standardgateway:"), NULL, LAYOUT_CENTER_Y | LAYOUT_FILL_COLUMN);
		gw = new IPField(m1, LAYOUT_RIGHT);
		dnsAuto = new FXRadioButton(p, TR("O&btain DNS server address automatically", "DNS-Serveradresse automatisch &beziehen"), this, ID_DNSAUTO, RADIOBUTTON_NORMAL, 0,0,0,0, 8,2,6,2);
		FXGroupBox* g2 = new FXGroupBox(p, "", FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 8,8,2,8);
		dnsMan = new FXRadioButton(g2, TR("Us&e the following DNS server addresses:", "Folgende &DNS-Serveradressen verwenden:"), this, ID_DNSMAN);
		FXMatrix* m2 = new FXMatrix(g2, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 20,4);
		lDns1 = new FXLabel(m2, TR("&Preferred DNS server:", "Bevorzugter DNS-Server:"), NULL, LAYOUT_CENTER_Y | LAYOUT_FILL_COLUMN);
		dns1 = new IPField(m2, LAYOUT_RIGHT);
		lDns2 = new FXLabel(m2, TR("&Alternate DNS server:", "&Alternativer DNS-Server:"), NULL, LAYOUT_CENTER_Y | LAYOUT_FILL_COLUMN);
		dns2 = new IPField(m2, LAYOUT_RIGHT);
		new FXButton(p, TR("Ad&vanced...", "&Erweitert..."), NULL, this, ID_ADV, BUTTON_NORMAL | LAYOUT_RIGHT, 0,0,0,0, 12,12,3,3);

		FXHorizontalFrame* b = new FXHorizontalFrame(mainv, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		new FXButton(b, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 16,16,3,3);
		new FXButton(b, TR("Cancel", "Abbrechen"), NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL, 0,0,0,0, 16,16,3,3);
		load();
	}

	void load() {
		ipAuto->setCheck(conf.dhcp);
		ipMan->setCheck(!conf.dhcp);
		ip->set(conf.addrs.empty() ? "" : conf.addrs[0].first);
		mask->set(conf.addrs.empty() ? "" : conf.addrs[0].second);
		gw->set(conf.gws.empty() ? "" : conf.gws[0].first);
		dnsAuto->setCheck(conf.dnsAuto && conf.dhcp);
		dnsMan->setCheck(!conf.dnsAuto || !conf.dhcp);
		dns1->set(conf.dns.size() > 0 ? conf.dns[0] : "");
		dns2->set(conf.dns.size() > 1 ? conf.dns[1] : "");
		updateState();
	}

	void updateState() {
		bool man = ipMan->getCheck();
		ip->setEnabled(man); mask->setEnabled(man); gw->setEnabled(man);
		if (man) { lIp->enable(); lMask->enable(); lGw->enable(); } else { lIp->disable(); lMask->disable(); lGw->disable(); }
		// Feste IP-Adresse -> DNS kann nicht automatisch kommen (wie im Original)
		if (man) { dnsAuto->setCheck(false); dnsMan->setCheck(true); dnsAuto->disable(); }
		else dnsAuto->enable();
		bool dman = dnsMan->getCheck();
		dns1->setEnabled(dman); dns2->setEnabled(dman);
		if (dman) { lDns1->enable(); lDns2->enable(); } else { lDns1->disable(); lDns2->disable(); }
	}

	// Formular -> conf (weitere Adressen/Gateways/DNS aus "Erweitert" bleiben)
	bool collect(bool validate) {
		IpConf c = conf;
		c.dhcp = ipAuto->getCheck();
		if (!c.dhcp) {
			std::string a = ip->get(), m = mask->get(), g = gw->get();
			unsigned va, vm, vg;
			if (validate) {
				if (!parseIp(a, va) || va == 0) { errorBox(this, "TCP/IP", TR("Please enter a valid IP address.", "Geben Sie eine gültige IP-Adresse ein.")); return false; }
				if (m.empty()) {
					// wie Windows: Maske aus der Adressklasse vorschlagen
					unsigned first = va >> 24;
					mask->set(first < 128 ? "255.0.0.0" : first < 192 ? "255.255.0.0" : "255.255.255.0");
					m = mask->get();
				}
				if (prefixFromMask(m) <= 0 || !parseIp(m, vm)) { errorBox(this, "TCP/IP", TR("The subnet mask is invalid.", "Die Subnetzmaske ist ungültig.")); return false; }
				if (!g.empty()) {
					if (!parseIp(g, vg)) { errorBox(this, "TCP/IP", TR("The default gateway is invalid.", "Das Standardgateway ist ungültig.")); return false; }
					if ((vg & vm) != (va & vm)) {
						if (FXMessageBox::warning(this, MBOX_YES_NO, "TCP/IP", "%s",
						        TR("The default gateway is not on the same network segment (subnet) that is defined by\nthe IP address and subnet mask. Do you want to save this configuration?",
						           "Das Standardgateway befindet sich nicht im selben Netzwerksegment (Subnetz), das\ndurch die IP-Adresse und Subnetzmaske definiert ist. Möchten Sie die\nKonfiguration speichern?")) != MBOX_CLICKED_YES) return false;
					}
				}
			}
			if (a.empty()) { if (!c.addrs.empty()) c.addrs.erase(c.addrs.begin()); }
			else if (c.addrs.empty()) c.addrs.push_back({ a, m });
			else c.addrs[0] = { a, m };
			if (g.empty()) { if (!c.gws.empty()) c.gws.erase(c.gws.begin()); }
			else if (c.gws.empty()) c.gws.push_back({ g, "" });
			else c.gws[0].first = g;
		} else {
			c.addrs.clear();
			c.gws.clear();
		}
		c.dnsAuto = c.dhcp && dnsAuto->getCheck();
		if (!c.dnsAuto) {
			std::vector<std::string> rest;
			for (size_t i = 2; i < c.dns.size(); i++) rest.push_back(c.dns[i]);
			c.dns.clear();
			std::string d1 = dns1->get(), d2 = dns2->get();
			unsigned v;
			if (validate && ((!d1.empty() && !parseIp(d1, v)) || (!d2.empty() && !parseIp(d2, v)))) {
				errorBox(this, "TCP/IP", TR("The DNS server address is invalid.", "Die DNS-Serveradresse ist ungültig."));
				return false;
			}
			if (!d1.empty()) c.dns.push_back(d1);
			if (!d2.empty()) c.dns.push_back(d2);
			c.dns.insert(c.dns.end(), rest.begin(), rest.end());
			if (validate && c.dns.empty() && !c.dhcp) {
				errorBox(this, "TCP/IP", TR("Please enter at least one DNS server.", "Geben Sie mindestens einen DNS-Server an."));
				return false;
			}
		} else {
			c.dns.clear();
		}
		conf = c;
		return true;
	}

	long onCmd(FXObject*, FXSelector sel, void*) {
		int id = FXSELID(sel);
		switch (id) {
		case ID_IPAUTO: ipAuto->setCheck(true); ipMan->setCheck(false); updateState(); break;
		case ID_IPMAN: ipMan->setCheck(true); ipAuto->setCheck(false); updateState(); ip->focusFirst(); break;
		case ID_DNSAUTO: dnsAuto->setCheck(true); dnsMan->setCheck(false); updateState(); break;
		case ID_DNSMAN: dnsMan->setCheck(true); dnsAuto->setCheck(false); updateState(); break;
		case ID_ADV: {
			if (!collect(false)) break;
			AdvancedDialog adv(this, conf);
			if (adv.execute(PLACEMENT_OWNER)) { conf = adv.conf; load(); }
			break;
		}
		case ID_OK:
			if (collect(true)) handle(this, FXSEL(SEL_COMMAND, FXDialogBox::ID_ACCEPT), NULL);
			break;
		}
		return 1;
	}
};
FXDEFMAP(TcpipDialog) TcpipDialogMap[] = {
	FXMAPFUNCS(SEL_COMMAND, TcpipDialog::ID_IPAUTO, TcpipDialog::ID_OK, TcpipDialog::onCmd),
};
FXIMPLEMENT(TcpipDialog, FXDialogBox, TcpipDialogMap, ARRAYNUMBER(TcpipDialogMap))

// ---------------------------------------------------------------------
// Eigenschaften von LAN-Verbindung
// ---------------------------------------------------------------------
static std::string adapterName(const std::string& ifn) {
	std::string out;
	runCapture("udevadm info -q property -p /sys/class/net/" + ifn, out);
	std::string vendor, model;
	std::istringstream ss(out);
	std::string l;
	while (std::getline(ss, l)) {
		if (l.compare(0, 23, "ID_VENDOR_FROM_DATABASE") == 0) vendor = l.substr(24);
		if (l.compare(0, 22, "ID_MODEL_FROM_DATABASE") == 0) model = l.substr(23);
	}
	if (!model.empty()) {
		// "Red Hat, Inc." + "Virtio 1.0 network device"
		std::string v = vendor.substr(0, vendor.find(','));
		return (v.empty() || model.find(v) != std::string::npos) ? model : v + " " + model;
	}
	char buf[512];
	ssize_t n = readlink(("/sys/class/net/" + ifn + "/device/driver").c_str(), buf, sizeof(buf) - 1);
	if (n > 0) { buf[n] = 0; std::string d = buf; return d.substr(d.rfind('/') + 1) + TR(" network adapter", "-Netzwerkadapter"); }
	return ifn;
}

class LanPropsDialog : public FXDialogBox {
	FXDECLARE(LanPropsDialog)
protected:
	LanPropsDialog() {}
public:
	enum { ID_LIST = FXDialogBox::ID_LAST, ID_PROPS, ID_OK };
	NetCtx ctx;
	IpConf orig, conf;
	FXList* list = NULL;
	FXLabel* desc = NULL;
	FXButton* propsBtn = NULL;
	FXCheckButton* tray = NULL;
	std::vector<FXIcon*> icons;

	LanPropsDialog(FXWindow* owner, const char* ifname, FXIcon* lanIcon) : FXDialogBox(owner, "",
			DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 8,8,8,8, 0,8) {
		ctx.ifname = ifname;
		setTitle((std::string(TR("", "Eigenschaften von ")) + ifname + TR(" Properties", "")).c_str());
		orig = conf = readConf(ctx);
		FXApp* a = getApp();
		FXVerticalFrame* mainv = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,8);
		FXTabBook* tb = new FXTabBook(mainv, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXTabItem(tb, TR("General", "Allgemein"), NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,1,2);
		FXVerticalFrame* p = new FXVerticalFrame(tb, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6);
		new FXLabel(p, TR("Connect using:", "Verbindung herstellen unter Verwendung von:"), NULL, JUSTIFY_LEFT);
		FXHorizontalFrame* ad = new FXHorizontalFrame(p, FRAME_SUNKEN | LAYOUT_FILL_X, 0,0,0,0, 4,4,3,3, 6,0);
		FXIcon* nic = loadIcon16(a, "gnome-dev-ethernet");
		if (nic) icons.push_back(nic);
		new FXLabel(ad, adapterName(ifname).c_str(), nic, ICON_BEFORE_TEXT | JUSTIFY_LEFT | LAYOUT_FILL_X);
		FXButton* cfg = new FXButton(p, TR("&Configure", "&Konfigurieren"), NULL, NULL, 0, BUTTON_NORMAL | LAYOUT_RIGHT, 0,0,0,0, 10,10,2,2);
		cfg->disable();
		new FXLabel(p, TR("Components checked are used by this connection:", "Aktivierte Komponenten werden von dieser Verbindung verwendet:"), NULL, JUSTIFY_LEFT);
		FXHorizontalFrame* lf = new FXHorizontalFrame(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,82, 0,0,0,0);
		list = new FXList(lf, this, ID_LIST, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		// Client/Freigabe: angehakt, wenn das Linux-Gegenstück da ist
		std::string o;
		bool client = runCapture("command -v smbclient || command -v mount.cifs", o) == 0;
		bool share = runCapture("systemctl is-active --quiet smbd || systemctl is-active --quiet samba-ad-dc", o) == 0;
		addComponent(TR("Client for Microsoft Networks", "Client für Microsoft-Netzwerke"), "computer", client);
		addComponent(TR("File and Printer Sharing for Microsoft Networks", "Datei- und Druckerfreigabe für Microsoft-Netzwerke"), "printer", share);
		addComponent(TR("Internet Protocol (TCP/IP)", "Internetprotokoll (TCP/IP)"), "network-wired", true);
		FXHorizontalFrame* bb = new FXHorizontalFrame(p, LAYOUT_FILL_X | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,2,0, 8,0);
		(new FXButton(bb, TR("I&nstall...", "&Installieren..."), NULL, NULL, 0, BUTTON_NORMAL | LAYOUT_FILL_X, 0,0,0,0, 6,6,2,2))->disable();
		(new FXButton(bb, TR("&Uninstall", "&Deinstallieren"), NULL, NULL, 0, BUTTON_NORMAL | LAYOUT_FILL_X, 0,0,0,0, 6,6,2,2))->disable();
		propsBtn = new FXButton(bb, TR("P&roperties", "&Eigenschaften"), NULL, this, ID_PROPS, BUTTON_NORMAL | LAYOUT_FILL_X, 0,0,0,0, 6,6,2,2);
		FXGroupBox* g = new FXGroupBox(p, TR("Description", "Beschreibung"), GROUPBOX_NORMAL | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,2,8);
		desc = new FXLabel(g, "", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,40);
		tray = new FXCheckButton(p, TR("Sho&w icon in taskbar when connected", "&Symbol bei Verbindung in der Taskleiste anzeigen"), NULL, 0, CHECKBUTTON_NORMAL, 0,0,0,0, 0,0,6,0);

		FXHorizontalFrame* b = new FXHorizontalFrame(mainv, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		new FXButton(b, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 16,16,3,3);
		new FXButton(b, TR("Cancel", "Abbrechen"), NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL, 0,0,0,0, 16,16,3,3);
		list->setCurrentItem(0);
		list->selectItem(0);
		updateDesc();
		(void)lanIcon;
	}
	virtual ~LanPropsDialog() { for (auto i : icons) delete i; }

	void addComponent(const char* text, const char* icon, bool checked) {
		FXIcon* comp = loadIcon16(getApp(), icon);
		FXIcon* ic = checkedIcon(getApp(), comp, checked);
		delete comp;
		icons.push_back(ic);
		list->appendItem(text, ic);
	}

	void updateDesc() {
		static const char* descs[3][2] = {
			{ "Allows your computer to access resources on a Microsoft network.",
			  "Ermöglicht den Zugriff auf Ressourcen in einem\nMicrosoft-Netzwerk." },
			{ "Allows other computers to access resources on your computer using a\nMicrosoft network.",
			  "Ermöglicht anderen Computern den Zugriff auf Ressourcen auf\nIhrem Computer, indem ein Microsoft-Netzwerk verwendet wird." },
			{ "Transmission Control Protocol/Internet Protocol. The default wide\narea network protocol that provides communication across diverse\ninterconnected networks.",
			  "TCP/IP, das Standardprotokoll für WAN-Netzwerke, das den\nDatenaustausch über verschiedene, miteinander verbundene\nNetzwerke ermöglicht." },
		};
		int cur = list->getCurrentItem();
		if (cur < 0 || cur > 2) cur = 0;
		desc->setText(descs[cur][german ? 1 : 0]);
		// Eigenschaften gibt es hier nur für TCP/IP
		if (cur == 2) propsBtn->enable(); else propsBtn->disable();
	}

	long onList(FXObject*, FXSelector sel, void*) {
		updateDesc();
		if (FXSELTYPE(sel) == SEL_DOUBLECLICKED && list->getCurrentItem() == 2) handle(this, FXSEL(SEL_COMMAND, ID_PROPS), NULL);
		return 1;
	}

	long onProps(FXObject*, FXSelector, void*) {
		TcpipDialog dlg(this, conf);
		if (dlg.execute(PLACEMENT_OWNER)) conf = dlg.conf;
		return 1;
	}

	long onOk(FXObject*, FXSelector, void*) {
		if (!(conf == orig)) {
			getApp()->beginWaitCursor();
			std::string log;
			bool ok = applyConf(ctx, conf, log);
			getApp()->endWaitCursor();
			if (!ok) {
				std::string t = trim(log);
				if (t.size() > 1500) t = "..." + t.substr(t.size() - 1500);
				errorBox(this, TR("Local Area Connection", "LAN-Verbindung"),
					std::string(TR("The settings could not be applied.", "Die Einstellungen konnten nicht übernommen werden.")) +
					(t.empty() ? "" : "\n\n" + t));
				return 1;
			}
		}
		handle(this, FXSEL(SEL_COMMAND, FXDialogBox::ID_ACCEPT), NULL);
		return 1;
	}
};
FXDEFMAP(LanPropsDialog) LanPropsDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, LanPropsDialog::ID_LIST, LanPropsDialog::onList),
	FXMAPFUNC(SEL_CHANGED, LanPropsDialog::ID_LIST, LanPropsDialog::onList),
	FXMAPFUNC(SEL_DOUBLECLICKED, LanPropsDialog::ID_LIST, LanPropsDialog::onList),
	FXMAPFUNC(SEL_COMMAND, LanPropsDialog::ID_PROPS, LanPropsDialog::onProps),
	FXMAPFUNC(SEL_COMMAND, LanPropsDialog::ID_OK, LanPropsDialog::onOk),
};
FXIMPLEMENT(LanPropsDialog, FXDialogBox, LanPropsDialogMap, ARRAYNUMBER(LanPropsDialogMap))

void showLanProperties(FXWindow* owner, const char* ifname, FXIcon* lanIcon, FXCheckButton* trayCheck) {
	LanPropsDialog dlg(owner, ifname, lanIcon);
	if (trayCheck) dlg.tray->setCheck(trayCheck->getCheck());
	if (dlg.execute(PLACEMENT_OWNER) && trayCheck) trayCheck->setCheck(dlg.tray->getCheck());
}

// ---------------------------------------------------------------------
// Selbsttest der Dateiumschreibung (ohne GUI):
//   ncpastat --selftest-interfaces DATEI IFNAME dhcp|static IP MASKE GW DNS...
// ---------------------------------------------------------------------
int lanpropSelftest(int argc, char** argv) {
	if (argc < 5) return 2;
	IpConf c;
	c.dhcp = std::string(argv[4]) == "dhcp";
	if (!c.dhcp && argc >= 8) {
		c.addrs.push_back({ argv[5], argv[6] });
		c.gws.push_back({ argv[7], "" });
		for (int i = 8; i < argc; i++) c.dns.push_back(argv[i]);
		c.dnsAuto = false;
	} else if (c.dhcp) {
		for (int i = 5; i < argc; i++) c.dns.push_back(argv[i]);
		c.dnsAuto = c.dns.empty();
	}
	bool found;
	fputs(rewriteInterfaces(readFile(argv[2]), argv[3], c, found).c_str(), stdout);
	fputs("----- dhcpcd.conf\n", stdout);
	fputs(rewriteDhcpcd("", argv[3], c).c_str(), stdout);
	return 0;
}
