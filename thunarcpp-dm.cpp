#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <unistd.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <pwd.h>
#include <grp.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <linux/vt.h>

struct PamMsg { int msg_style; const char* msg; };
struct PamResp { char* resp; int resp_retcode; };
struct PamConv { int (*conv)(int, const PamMsg**, PamResp**, void*); void* appdata_ptr; };

static std::string g_pam_pw;
static int pam_conv_cb(int n, const PamMsg** msg, PamResp** resp, void*) {
	if (n <= 0 || !resp) return 19;
	auto* r = static_cast<PamResp*>(std::calloc(n, sizeof(PamResp)));
	if (!r) return 19;
	for (int i = 0; i < n; ++i) {
		if (msg[i]->msg_style == 1) r[i].resp = strdup(g_pam_pw.c_str());
	}
	*resp = r;
	return 0;
}

static bool run_pam_session(const std::string& user, const std::string& pw, const std::string& tty, const std::string& disp, const std::string& exec_cmd) {
	void* lib = dlopen("libpam.so.0", RTLD_LAZY);
	if (!lib) return false;
	auto p_start = reinterpret_cast<int(*)(const char*, const char*, const PamConv*, void**)>(dlsym(lib, "pam_start"));
	auto p_set = reinterpret_cast<int(*)(void*, int, const void*)>(dlsym(lib, "pam_set_item"));
	auto p_auth = reinterpret_cast<int(*)(void*, int)>(dlsym(lib, "pam_authenticate"));
	auto p_acct = reinterpret_cast<int(*)(void*, int)>(dlsym(lib, "pam_acct_mgmt"));
	auto p_cred = reinterpret_cast<int(*)(void*, int)>(dlsym(lib, "pam_setcred"));
	auto p_open = reinterpret_cast<int(*)(void*, int)>(dlsym(lib, "pam_open_session"));
	auto p_close = reinterpret_cast<int(*)(void*, int)>(dlsym(lib, "pam_close_session"));
	auto p_env = reinterpret_cast<char**(*)(void*)>(dlsym(lib, "pam_getenvlist"));
	auto p_end = reinterpret_cast<int(*)(void*, int)>(dlsym(lib, "pam_end"));
	if (!p_start || !p_auth || !p_open || !p_end) { dlclose(lib); return false; }

	g_pam_pw = pw;
	PamConv conv{pam_conv_cb, nullptr};
	void* pamh = nullptr;
	if (p_start("thunarcpp-dm", user.c_str(), &conv, &pamh) != 0) { dlclose(lib); return false; }
	if (p_set) { p_set(pamh, 3, tty.c_str()); p_set(pamh, 4, "localhost"); }
	int rc = p_auth(pamh, 0);
	if (rc == 0 && p_acct) rc = p_acct(pamh, 0);
	if (rc == 0 && p_cred) rc = p_cred(pamh, 2);
	if (rc == 0) rc = p_open(pamh, 0);
	std::fill(g_pam_pw.begin(), g_pam_pw.end(), '\0'); g_pam_pw.clear();
	if (rc != 0) { p_end(pamh, rc); dlclose(lib); return false; }

	struct passwd* pw_ent = getpwnam(user.c_str());
	if (!pw_ent) { if (p_close) p_close(pamh, 0); p_end(pamh, 0); dlclose(lib); return false; }
	char** penv = p_env ? p_env(pamh) : nullptr;
	pid_t spid = fork();
	if (spid == 0) {
		setsid();
		if (initgroups(pw_ent->pw_name, pw_ent->pw_gid) != 0 || setgid(pw_ent->pw_gid) != 0 || setuid(pw_ent->pw_uid) != 0) _exit(126);
		clearenv();
		for (int i = 0; penv && penv[i]; ++i) putenv(penv[i]);
		setenv("HOME", pw_ent->pw_dir, 1);
		setenv("USER", pw_ent->pw_name, 1);
		setenv("LOGNAME", pw_ent->pw_name, 1);
		setenv("SHELL", pw_ent->pw_shell && *pw_ent->pw_shell ? pw_ent->pw_shell : "/bin/sh", 1);
		setenv("DISPLAY", disp.c_str(), 1);
		setenv("XDG_SESSION_TYPE", "x11", 1);
		setenv("XDG_SESSION_CLASS", "user", 1);
		setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
		std::string xa = std::string(pw_ent->pw_dir) + "/.Xauthority";
		std::ifstream src("/run/thunarcpp-dm/Xauthority", std::ios::binary);
		if (std::ofstream dst(xa, std::ios::binary); src && dst) dst << src.rdbuf();
		chmod(xa.c_str(), 0600);
		setenv("XAUTHORITY", xa.c_str(), 1);
		if (chdir(pw_ent->pw_dir) != 0) { if (chdir("/") != 0) _exit(126); }
		execl("/bin/sh", "/bin/sh", "-c", exec_cmd.c_str(), nullptr);
		_exit(127);
	}
	int wst = 0;
	while (waitpid(spid, &wst, 0) < 0) {}
	if (p_close) p_close(pamh, 0);
	if (p_cred) p_cred(pamh, 4);
	p_end(pamh, 0);
	dlclose(lib);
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
	std::string disp = ":0", vt_arg = "vt" + std::to_string(vt), tty_s = "tty" + std::to_string(vt);
	while (true) {
		unlink("/run/thunarcpp-dm/Xauthority");
		int rc_xa = system("mcookie | xargs -I{} xauth -f /run/thunarcpp-dm/Xauthority add :0 . {} >/dev/null 2>&1");
		(void)rc_xa;
		chmod("/run/thunarcpp-dm/Xauthority", 0644);
		pid_t xpid = fork();
		if (xpid == 0) {
			execlp("Xorg", "Xorg", disp.c_str(), vt_arg.c_str(), "-auth", "/run/thunarcpp-dm/Xauthority", "-novtswitch", "-nolisten", "tcp", nullptr);
			_exit(127);
		}
		for (int i = 0; i < 40 && access("/tmp/.X11-unix/X0", F_OK) != 0; ++i) usleep(100000);
		int pfd[2];
		if (pipe(pfd) != 0) { kill(xpid, SIGTERM); waitpid(xpid, nullptr, 0); sleep(1); continue; }
		pid_t gpid = fork();
		if (gpid == 0) {
			close(pfd[0]);
			dup2(pfd[1], STDOUT_FILENO);
			close(pfd[1]);
			setenv("DISPLAY", disp.c_str(), 1);
			setenv("XAUTHORITY", "/run/thunarcpp-dm/Xauthority", 1);
			setenv("NO_AT_BRIDGE", "1", 1);
			setenv("TPP_DM_SOCKET", "1", 1);
			execl("/usr/bin/thunarcpp", "/usr/bin/thunarcpp", "--greeter", nullptr);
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
			if (run_pam_session(user, pw, tty_s, disp, eff_cmd)) {
				unlink("/run/thunarcpp-dm/auth-failed");
				if (std::ofstream lf("/var/lib/thunarcpp-dm/last-login"); lf) lf << user << "\n" << eff_cmd << "\n";
			} else {
				if (std::ofstream ff("/run/thunarcpp-dm/auth-failed"); ff) ff << "1\n";
			}
		}
		kill(xpid, SIGTERM);
		waitpid(xpid, nullptr, 0);
	}
	return 0;
}
