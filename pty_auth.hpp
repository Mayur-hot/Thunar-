#pragma once
#include <string>
#include <cstring>
#include <cstdlib>
#include <unistd.h>
#include <fcntl.h>
#include <pty.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>

inline bool verify_linux_user_password_for_user(const std::string& user, const std::string& pw) {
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
		if (poll(&pfd, 1, 50) > 0 && (pfd.revents & POLLIN)) {
			ssize_t nr = read(mfd, pbuf, sizeof(pbuf) - 1);
			if (nr > 0) { acc.append(pbuf, nr); if (acc.find(':') != std::string::npos) { got_prompt = true; break; } }
		}
		int wst = 0;
		if (waitpid(pid, &wst, WNOHANG) == pid) { close(mfd); return WIFEXITED(wst) && WEXITSTATUS(wst) == 0; }
	}
	if (!got_prompt) usleep(100000);
	std::string line = pw + "\n";
	ssize_t wr = write(mfd, line.data(), line.size()); (void)wr;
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
