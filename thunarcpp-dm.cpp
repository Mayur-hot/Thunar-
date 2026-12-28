#include <memory>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <algorithm>
#include <unistd.h>
#include <fcntl.h>
#include <pty.h>
#include <poll.h>
#include <pwd.h>
#include <grp.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <linux/vt.h>
#include <dlfcn.h>

static bool verify_user_pw_pty(const std::string& user, const std::string& pw) {
	if (user.empty() || pw.empty()) return false;
	int mfd = -1;
	pid_t pid = forkpty(&mfd, nullptr, nullptr, nullptr);
	if (pid < 0) return false;
	if (pid == 0) {
		setenv("LC_ALL", "C", 1);
		execlp("su", "su", user.c_str(), "-s", "/bin/sh", "-c", "true", nullptr);
		_exit(127);
	}
	struct pollfd pfd{mfd, POLLIN, 0};
	char pbuf[256];
	std::string acc;
	bool got_prompt = false;
	for (int w_ms = 0; w_ms < 5000; w_ms += 50) {
		int pr = poll(&pfd, 1, 50);
		if (pr > 0 && (pfd.revents & POLLIN)) {
			ssize_t nr = read(mfd, pbuf, sizeof(pbuf) - 1);
			if (nr > 0) {
				acc.append(pbuf, nr);
				if (acc.find(':') != std::string::npos) { got_prompt = true; break; }
			}
		}
		int wst = 0;
		if (waitpid(pid, &wst, WNOHANG) == pid) {
			close(mfd);
			return WIFEXITED(wst) && WEXITSTATUS(wst) == 0;
		}
	}
	if (!got_prompt) usleep(100000);
	std::string line = pw + "\n";
	ssize_t wr = write(mfd, line.data(), line.size());
	(void)wr;
	int st = 0;
	fcntl(mfd, F_SETFL, O_NONBLOCK);
	char drain[256];
	for (int i = 0; i < 80; ++i) {
		while (read(mfd, drain, sizeof(drain)) > 0) {}
		if (waitpid(pid, &st, WNOHANG) == pid) break;
		usleep(50000);
	}
	explicit_bzero(line.data(), line.size());
	if (waitpid(pid, &st, WNOHANG) != pid) { kill(pid, SIGKILL); waitpid(pid, &st, 0); }
	close(mfd);
	return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}


struct PamSessionHandle {
	void* dl = nullptr;
	void* pamh = nullptr;
	int (*fn_end)(void*, int) = nullptr;
	int (*fn_close)(void*, int) = nullptr;
	~PamSessionHandle() {
		if (pamh && fn_close) fn_close(pamh, 0);
		if (pamh && fn_end) fn_end(pamh, 0);
		if (dl) dlclose(dl);
	}
};

struct PamAppData { const char* pw; };
extern "C" int tpp_pam_conv(int n, const void** msg, void** resp, void* appdata) {
	if (n <= 0 || !resp || !appdata) return 19;
	struct PamMsg { int style; const char* str; };
	struct PamResp { char* str; int ret; };
	auto* r = static_cast<PamResp*>(std::calloc(static_cast<size_t>(n), sizeof(PamResp)));
	if (!r) return 19;
	const char* pw = static_cast<PamAppData*>(appdata)->pw;
	for (int i = 0; i < n; ++i) {
		int st = static_cast<const PamMsg*>(msg[i])->style;
		if (st == 1 || st == 2) r[i].str = strdup(pw ? pw : "");
	}
	*resp = r;
	return 0;
}

static int open_pam_session(const std::string& user, const std::string& pw, const std::string& disp, int vt, PamSessionHandle& out) {
	void* dl = dlopen("libpam.so.0", RTLD_NOW | RTLD_LOCAL);
	if (!dl) dl = dlopen("libpam.so", RTLD_NOW | RTLD_LOCAL);
	if (!dl) return -1;
	using fn_start_t = int (*)(const char*, const char*, const void*, void**);
	using fn_op_t = int (*)(void*, int);
	using fn_item_t = int (*)(void*, int, const void*);
	using fn_put_t = int (*)(void*, const char*);
	auto p_start = reinterpret_cast<fn_start_t>(dlsym(dl, "pam_start"));
	auto p_auth = reinterpret_cast<fn_op_t>(dlsym(dl, "pam_authenticate"));
	auto p_acct = reinterpret_cast<fn_op_t>(dlsym(dl, "pam_acct_mgmt"));
	auto p_cred = reinterpret_cast<fn_op_t>(dlsym(dl, "pam_setcred"));
	auto p_open = reinterpret_cast<fn_op_t>(dlsym(dl, "pam_open_session"));
	auto p_close = reinterpret_cast<fn_op_t>(dlsym(dl, "pam_close_session"));
	auto p_end = reinterpret_cast<fn_op_t>(dlsym(dl, "pam_end"));
	auto p_item = reinterpret_cast<fn_item_t>(dlsym(dl, "pam_set_item"));
	auto p_put = reinterpret_cast<fn_put_t>(dlsym(dl, "pam_putenv"));
	if (!p_start || !p_auth || !p_acct || !p_cred || !p_open || !p_end) { dlclose(dl); return -1; }
	PamAppData ad{pw.c_str()};
	struct { int (*conv)(int, const void**, void**, void*); void* appdata; } conv{tpp_pam_conv, &ad};
	void* pamh = nullptr;
	const char* svc = (access("/etc/pam.d/login", F_OK) == 0) ? "login" : "su";
	if (p_start(svc, user.c_str(), &conv, &pamh) != 0 || !pamh) { dlclose(dl); return -1; }
	if (p_item) {
		std::string tty = "tty" + std::to_string(vt);
		p_item(pamh, 3, tty.c_str());
		p_item(pamh, 8, disp.c_str());
	}
	if (p_put) {
		p_put(pamh, "XDG_SESSION_TYPE=x11");
		p_put(pamh, "XDG_SESSION_CLASS=user");
		p_put(pamh, "XDG_SESSION_DESKTOP=thunarcpp");
		p_put(pamh, "XDG_SEAT=seat0");
		p_put(pamh, ("XDG_VTNR=" + std::to_string(vt)).c_str());
	}
	int rc = p_auth(pamh, 0);
	if (rc == 0) rc = p_acct(pamh, 0);
	if (rc == 0) rc = p_cred(pamh, 0x0002);
	if (rc == 0) rc = p_open(pamh, 0);
	if (rc != 0) { p_end(pamh, rc); dlclose(dl); return 0; }
	out.dl = dl; out.pamh = pamh; out.fn_end = p_end; out.fn_close = p_close;
	return 1;
}

static bool launch_user_session(const std::string& user, const std::string& pw, const std::string& disp, int vt, const std::string& exec_cmd) {
	auto pam_sess = std::make_unique<PamSessionHandle>();
	int pam_rc = open_pam_session(user, pw, disp, vt, *pam_sess);
	if (pam_rc == 0) return false;
	if (pam_rc < 0 && !verify_user_pw_pty(user, pw)) return false;
	struct passwd* pw_ent = getpwnam(user.c_str());
	if (!pw_ent) return false;
	std::string rdir = "/run/user/" + std::to_string(pw_ent->pw_uid);
	mkdir("/run/user", 0755);
	mkdir(rdir.c_str(), 0700);
	if (chown(rdir.c_str(), pw_ent->pw_uid, pw_ent->pw_gid) != 0) {}
	chmod(rdir.c_str(), 0700);
	std::string xa = std::string(pw_ent->pw_dir) + "/.Xauthority";
	{
		std::ifstream src("/run/thunarcpp-dm/Xauthority", std::ios::binary);
		if (std::ofstream dst(xa, std::ios::binary | std::ios::trunc); src && dst) dst << src.rdbuf();
		if (chown(xa.c_str(), pw_ent->pw_uid, pw_ent->pw_gid) != 0) {}
		chmod(xa.c_str(), 0600);
	}
	pid_t spid = fork();
	if (spid == 0) {
		setsid();
		if (initgroups(pw_ent->pw_name, pw_ent->pw_gid) != 0 || setgid(pw_ent->pw_gid) != 0 || setuid(pw_ent->pw_uid) != 0) _exit(126);
		clearenv();
		setenv("HOME", pw_ent->pw_dir, 1);
		setenv("USER", pw_ent->pw_name, 1);
		setenv("LOGNAME", pw_ent->pw_name, 1);
		setenv("SHELL", pw_ent->pw_shell && *pw_ent->pw_shell ? pw_ent->pw_shell : "/bin/sh", 1);
		setenv("DISPLAY", disp.c_str(), 1);
		setenv("XAUTHORITY", xa.c_str(), 1);
		setenv("XDG_RUNTIME_DIR", rdir.c_str(), 1);
		setenv("XDG_SESSION_TYPE", "x11", 1);
		setenv("XDG_SESSION_CLASS", "user", 1);
		setenv("XDG_SESSION_DESKTOP", "thunarcpp", 1);
		setenv("XDG_CURRENT_DESKTOP", "XFCE", 1);
		setenv("XDG_SEAT", "seat0", 1);
		setenv("XDG_VTNR", std::to_string(vt).c_str(), 1);
		setenv("GDK_BACKEND", "x11", 1);
		setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
		if (chdir(pw_ent->pw_dir) != 0) { if (chdir("/") != 0) _exit(126); }
		std::string qcmd = "'";
		for (char c : exec_cmd) { if (c == '\'') qcmd += "'\\''"; else qcmd += c; }
		qcmd += "'";
		std::string full = "if command -v dbus-run-session >/dev/null 2>&1; then exec dbus-run-session -- /bin/sh -c " + qcmd + "; else exec /bin/sh -c " + qcmd + "; fi";
		execl("/bin/sh", "/bin/sh", "-c", full.c_str(), nullptr);
		_exit(127);
	}
	int wst = 0;
	while (waitpid(spid, &wst, 0) < 0) {}
	return true;
}

int main() {
	if (geteuid() != 0) { std::fprintf(stderr, "thunarcpp-dm must run as root\n"); return 1; }
	signal(SIGPIPE, SIG_IGN);
	mkdir("/run/thunarcpp-dm", 0755);
	mkdir("/var/lib/thunarcpp-dm", 0755);
	int rc_pl = system("command -v plymouth >/dev/null 2>&1 && plymouth quit --retain-splash >/dev/null 2>&1 || true"); (void)rc_pl;
	int vt = 7;
	if (int cfd = open("/dev/tty0", O_RDWR); cfd >= 0) {
		int q = 0;
		if (ioctl(cfd, VT_OPENQRY, &q) == 0 && q >= 2 && q <= 12) vt = q;
		ioctl(cfd, VT_ACTIVATE, vt);
		ioctl(cfd, VT_WAITACTIVE, vt);
		close(cfd);
	}
	std::string vt_arg = "vt" + std::to_string(vt);
	pid_t xpid = -1;
	std::string disp = ":0";
	int fail_streak = 0;

	auto ensure_xorg = [&]() -> bool {
		if (xpid > 0 && waitpid(xpid, nullptr, WNOHANG) == 0) return true;
		int dnum = 0;
		while (dnum < 10 && access(("/tmp/.X11-unix/X" + std::to_string(dnum)).c_str(), F_OK) == 0) ++dnum;
		disp = ":" + std::to_string(dnum);
		unlink("/run/thunarcpp-dm/Xauthority");
		int rc_xa = system(("mcookie | xargs -I{} xauth -f /run/thunarcpp-dm/Xauthority add " + disp + " . {} >/dev/null 2>&1").c_str());
		(void)rc_xa;
		chmod("/run/thunarcpp-dm/Xauthority", 0644);
		xpid = fork();
		if (xpid == 0) {
			const char* xorg_bin = "Xorg";
			for (const char* xb : {"/usr/bin/Xorg", "/usr/lib/xorg/Xorg", "/usr/libexec/Xorg", "/usr/X11R6/bin/Xorg"}) {
				if (access(xb, X_OK) == 0) { xorg_bin = xb; break; }
			}
			execlp(xorg_bin, "Xorg", disp.c_str(), vt_arg.c_str(), "-noreset", "-auth", "/run/thunarcpp-dm/Xauthority", "-nolisten", "tcp", nullptr);
			_exit(127);
		}
		std::string xs_sock = "/tmp/.X11-unix/X" + std::to_string(dnum);
		for (int i = 0; i < 60; ++i) {
			if (waitpid(xpid, nullptr, WNOHANG) == xpid) { xpid = -1; return false; }
			if (access(xs_sock.c_str(), F_OK) == 0) { usleep(150000); return true; }
			usleep(100000);
		}
		kill(xpid, SIGTERM); waitpid(xpid, nullptr, 0); xpid = -1;
		return false;
	};

	while (true) {
		if (!ensure_xorg()) { sleep(std::min(5, ++fail_streak)); continue; }
		fail_streak = 0;
		int pfd[2];
		if (pipe(pfd) != 0) { sleep(1); continue; }
		pid_t gpid = fork();
		if (gpid == 0) {
			close(pfd[0]);
			dup2(pfd[1], STDOUT_FILENO);
			close(pfd[1]);
			setenv("DISPLAY", disp.c_str(), 1);
			setenv("XAUTHORITY", "/run/thunarcpp-dm/Xauthority", 1);
			setenv("NO_AT_BRIDGE", "1", 1);
			setenv("XDG_RUNTIME_DIR", "/run/thunarcpp-dm", 1);
			setenv("TPP_DM_SOCKET", "1", 1);
			int rc_cur = system("xsetroot -solid '#0f1723' -cursor_name left_ptr >/dev/null 2>&1 || true");
			(void)rc_cur;
			const char* gbin = (access("/usr/local/bin/thunarcpp", X_OK) == 0) ? "/usr/local/bin/thunarcpp" : "/usr/bin/thunarcpp";
			execlp(gbin, gbin, "--greeter", nullptr);
			_exit(127);
		}
		close(pfd[1]);
		std::string payload; char buf[256]; ssize_t nr;
		while ((nr = read(pfd[0], buf, sizeof(buf))) > 0) payload.append(buf, nr);
		close(pfd[0]);
		waitpid(gpid, nullptr, 0);
		size_t t1 = payload.find('\t'), t2 = (t1 == std::string::npos) ? std::string::npos : payload.find('\t', t1 + 1);
		if (t2 != std::string::npos) {
			std::string user = payload.substr(0, t1);
			std::string pw = payload.substr(t1 + 1, t2 - t1 - 1);
			std::string cmd = payload.substr(t2 + 1);
			while (!cmd.empty() && (cmd.back() == '\n' || cmd.back() == '\r')) cmd.pop_back();
			std::string eff_cmd = cmd.empty() ? "thunarcpp-xsession" : cmd;
			bool ok = launch_user_session(user, pw, disp, vt, eff_cmd);
			explicit_bzero(pw.data(), pw.size());
			explicit_bzero(payload.data(), payload.size());
			if (ok) {
				unlink("/run/thunarcpp-dm/auth-failed");
				if (std::ofstream lf("/var/lib/thunarcpp-dm/last-login"); lf) lf << user << "\n" << eff_cmd << "\n";
				int rc_rot = system(("DISPLAY=" + disp + " XAUTHORITY=/run/thunarcpp-dm/Xauthority xauth -f /run/thunarcpp-dm/Xauthority generate " + disp + " . trusted >/dev/null 2>&1 || true").c_str()); (void)rc_rot;
				int rc_clr = system(("DISPLAY=" + disp + " XAUTHORITY=/run/thunarcpp-dm/Xauthority xsetroot -solid '#000000' >/dev/null 2>&1 || true").c_str());
				(void)rc_clr;
			} else {
				if (std::ofstream ff("/run/thunarcpp-dm/auth-failed"); ff) ff << "1\n";
			}
		} else {
			usleep(200000);
		}
	}
	return 0;
}
