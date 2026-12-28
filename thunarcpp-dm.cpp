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
	std::fill(line.begin(), line.end(), '\0');
	if (waitpid(pid, &st, WNOHANG) != pid) { kill(pid, SIGKILL); waitpid(pid, &st, 0); }
	close(mfd);
	return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static bool launch_user_session(const std::string& user, const std::string& pw, const std::string& disp, int vt, const std::string& exec_cmd) {
	if (!verify_user_pw_pty(user, pw)) return false;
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
		std::string full = "if command -v dbus-run-session >/dev/null 2>&1; then exec dbus-run-session -- " + exec_cmd + "; else exec " + exec_cmd + "; fi";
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
			execlp("Xorg", "Xorg", disp.c_str(), vt_arg.c_str(), "-auth", "/run/thunarcpp-dm/Xauthority", "-nolisten", "tcp", nullptr);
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
			bool ok = launch_user_session(user, pw, disp, vt, eff_cmd);
			std::fill(pw.begin(), pw.end(), '\0');
			std::fill(payload.begin(), payload.end(), '\0');
			if (ok) {
				unlink("/run/thunarcpp-dm/auth-failed");
				if (std::ofstream lf("/var/lib/thunarcpp-dm/last-login"); lf) lf << user << "\n" << eff_cmd << "\n";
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
