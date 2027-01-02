#pragma once
#include <gtk/gtk.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <thread>
#include <mutex>
#include <unordered_set>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <algorithm>
#include <memory>
#include "xfce_integration.hpp"
#include "i18n.hpp"

struct NetConnRow {
	std::string proc;
	pid_t pid = 0;
	std::string proto;
	std::string state;
	std::string local_ep;
	std::string remote_ep;
};

inline std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> read_iface_net_bytes() {
	std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> out;
	std::ifstream f("/proc/net/dev");
	std::string ln;
	int line_no = 0;
	while (std::getline(f, ln)) {
		if (++line_no <= 2) continue;
		size_t col = ln.find(':');
		if (col == std::string::npos) continue;
		std::string iface = ln.substr(0, col);
		size_t a = iface.find_first_not_of(" \t");
		if (a != std::string::npos) iface = iface.substr(a);
		if (iface.empty() || iface == "lo") continue;
		unsigned long long r_b=0, r_p=0, r_e=0, r_d=0, r_f=0, r_fr=0, r_c=0, r_m=0, t_b=0;
		if (std::sscanf(ln.c_str() + col + 1, "%llu %llu %llu %llu %llu %llu %llu %llu %llu",
		                &r_b, &r_p, &r_e, &r_d, &r_f, &r_fr, &r_c, &r_m, &t_b) == 9) {
			out[iface] = {r_b, t_b};
		}
	}
	return out;
}

inline std::string resolve_remote_endpoint_async(const std::string& ep) {
	if (ep.empty() || ep == "0.0.0.0:0" || ep == "[::]:0" || ep.rfind("127.", 0) == 0 || ep.rfind("[::1]:", 0) == 0) return ep;
	std::string ip = ep, port_part;
	if (ep.front() == '[') {
		size_t rb = ep.find(']');
		if (rb == std::string::npos) return ep;
		ip = ep.substr(1, rb - 1);
		port_part = ep.substr(rb + 1);
	} else if (size_t c = ep.rfind(':'); c != std::string::npos) {
		ip = ep.substr(0, c);
		port_part = ep.substr(c);
	}
	static std::mutex dns_mtx;
	static std::unordered_map<std::string, std::string> dns_cache;
	static std::unordered_set<std::string> in_flight;
	{
		std::lock_guard<std::mutex> lk(dns_mtx);
		if (auto it = dns_cache.find(ip); it != dns_cache.end())
			return it->second.empty() ? ep : (it->second + " (" + ip + port_part + ")");
		if (in_flight.size() >= 16 || !in_flight.insert(ip).second) return ep;
	}
	std::thread([ip]() {
		std::string host;
		sockaddr_in sa4{}; sockaddr_in6 sa6{}; char hbuf[NI_MAXHOST]{};
		if (inet_pton(AF_INET, ip.c_str(), &sa4.sin_addr) == 1) {
			sa4.sin_family = AF_INET;
			if (getnameinfo(reinterpret_cast<sockaddr*>(&sa4), sizeof(sa4), hbuf, sizeof(hbuf), nullptr, 0, NI_NAMEREQD) == 0) host = hbuf;
		} else if (inet_pton(AF_INET6, ip.c_str(), &sa6.sin6_addr) == 1) {
			if (IN6_IS_ADDR_V4MAPPED(&sa6.sin6_addr)) {
			sa4.sin_family = AF_INET;
			std::memcpy(&sa4.sin_addr, &sa6.sin6_addr.s6_addr[12], 4);
			if (getnameinfo(reinterpret_cast<sockaddr*>(&sa4), sizeof(sa4), hbuf, sizeof(hbuf), nullptr, 0, NI_NAMEREQD) == 0) host = hbuf;
		} else {
			sa6.sin6_family = AF_INET6;
			if (getnameinfo(reinterpret_cast<sockaddr*>(&sa6), sizeof(sa6), hbuf, sizeof(hbuf), nullptr, 0, NI_NAMEREQD) == 0) host = hbuf;
		}
		}
		std::lock_guard<std::mutex> lk(dns_mtx);
		in_flight.erase(ip);
		if (dns_cache.size() >= 512) dns_cache.clear();
		dns_cache[ip] = std::move(host);
	}).detach();
	return ep;
}

inline std::string decode_proc_net_addr(const std::string& hex_ep, bool is_v6) {
	size_t col = hex_ep.find(':');
	if (col == std::string::npos) return hex_ep;
	std::string ip_hex = hex_ep.substr(0, col);
	unsigned int port = static_cast<unsigned int>(std::strtoul(hex_ep.substr(col + 1).c_str(), nullptr, 16));
	if (!is_v6 && ip_hex.size() == 8) {
		uint32_t addr = static_cast<uint32_t>(std::strtoul(ip_hex.c_str(), nullptr, 16));
		char buf[INET_ADDRSTRLEN]{};
		inet_ntop(AF_INET, &addr, buf, sizeof(buf));
		return std::string(buf) + ":" + std::to_string(port);
	}
	if (is_v6 && ip_hex.size() == 32) {
		struct in6_addr a6{};
		for (int w = 0; w < 4; ++w) {
			uint32_t word = static_cast<uint32_t>(std::strtoul(ip_hex.substr(w * 8, 8).c_str(), nullptr, 16));
			std::memcpy(&a6.s6_addr[w * 4], &word, 4);
		}
		char buf[INET6_ADDRSTRLEN]{};
		inet_ntop(AF_INET6, &a6, buf, sizeof(buf));
		return "[" + std::string(buf) + "]:" + std::to_string(port);
	}
	return hex_ep;
}

inline const char* tcp_state_name(unsigned int st) {
	static const char* kStates[13] = {
		"UNKNOWN", "ESTABLISHED", "SYN_SENT", "SYN_RECV", "FIN_WAIT1", "FIN_WAIT2",
		"TIME_WAIT", "CLOSE", "CLOSE_WAIT", "LAST_ACK", "LISTEN", "CLOSING", "NEW_SYN_RECV"
	};
	return (st < 13) ? kStates[st] : "UNKNOWN";
}

inline std::vector<NetConnRow> scan_network_connections() {
	std::unordered_map<uint64_t, std::pair<pid_t, std::string>> inode_map;
	if (DIR* dp = opendir("/proc")) {
		struct dirent* de = nullptr;
		char lbuf[256], cbuf[64];
		while ((de = readdir(dp)) != nullptr) {
			if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
			pid_t pid = static_cast<pid_t>(std::atoi(de->d_name));
			if (pid <= 1) continue;
			std::string pdir = std::string("/proc/") + de->d_name;
			DIR* fdp = opendir((pdir + "/fd").c_str());
			if (!fdp) continue;
			std::string comm;
			struct dirent* fde = nullptr;
			while ((fde = readdir(fdp)) != nullptr) {
				if (fde->d_name[0] == '.') continue;
				ssize_t rl = readlink((pdir + "/fd/" + fde->d_name).c_str(), lbuf, sizeof(lbuf) - 1);
				if (rl > 9 && std::strncmp(lbuf, "socket:[", 8) == 0) {
					lbuf[rl] = '\0';
					uint64_t ino = std::strtoull(lbuf + 8, nullptr, 10);
					if (ino > 0) {
						if (comm.empty()) {
							int cfd = open((pdir + "/comm").c_str(), O_RDONLY | O_CLOEXEC);
							if (cfd >= 0) {
								ssize_t cr = read(cfd, cbuf, sizeof(cbuf) - 1); close(cfd);
								if (cr > 0) { while (cr > 0 && (cbuf[cr - 1] == '\n' || cbuf[cr - 1] == '\r')) --cr; cbuf[cr] = '\0'; comm = cbuf; }
							}
							if (comm.empty()) comm = "pid:" + std::to_string(pid);
						}
						inode_map[ino] = {pid, comm + " (" + std::to_string(pid) + ")"};
					}
				}
			}
			closedir(fdp);
		}
		closedir(dp);
	}
	std::vector<NetConnRow> out;
	const std::pair<const char*, const char*> files[4] = {
		{"/proc/net/tcp", "TCP"}, {"/proc/net/tcp6", "TCP6"},
		{"/proc/net/udp", "UDP"}, {"/proc/net/udp6", "UDP6"}
	};
	for (const auto& fp : files) {
		std::ifstream in(fp.first);
		std::string ln;
		bool hdr = true, is_v6 = (std::strchr(fp.second, '6') != nullptr), is_udp = (fp.second[0] == 'U');
		while (std::getline(in, ln)) {
			if (hdr) { hdr = false; continue; }
			std::istringstream iss(ln);
			std::string sl, loc, rem, st_hex, txrx, tr, retr, uid_s, to_s;
			uint64_t inode = 0;
			if (!(iss >> sl >> loc >> rem >> st_hex >> txrx >> tr >> retr >> uid_s >> to_s >> inode)) continue;
			unsigned int st_v = static_cast<unsigned int>(std::strtoul(st_hex.c_str(), nullptr, 16));
			std::string state = is_udp ? (rem.find(":0000") != std::string::npos ? "LISTEN" : "ACTIVE") : tcp_state_name(st_v);
			auto it = inode_map.find(inode);
			std::string pname = (it != inode_map.end()) ? it->second.second : "system / kernel";
			pid_t pid = (it != inode_map.end()) ? it->second.first : 0;
			out.push_back({std::move(pname), pid, fp.second, std::move(state), decode_proc_net_addr(loc, is_v6), decode_proc_net_addr(rem, is_v6)});
		}
	}
	return out;
}

inline GtkWidget*& net_monitor_win_ref() { static GtkWidget* w = nullptr; return w; }
inline void destroy_network_monitor_dialog() {
	if (net_monitor_win_ref() && GTK_IS_WIDGET(net_monitor_win_ref())) {
		gtk_widget_destroy(net_monitor_win_ref());
		net_monitor_win_ref() = nullptr;
	}
}

inline void show_network_monitor_dialog(GtkWindow* parent) {
	GtkWidget*& active_nm = net_monitor_win_ref();
	if (active_nm && GTK_IS_WINDOW(active_nm)) { gtk_window_present(GTK_WINDOW(active_nm)); return; }

	GtkWidget* dlg = gtk_dialog_new_with_buttons(tr("Live Network Activity Monitor (NetMon)"), parent,
		static_cast<GtkDialogFlags>(0), "_Close", GTK_RESPONSE_CLOSE, nullptr);
	active_nm = dlg;
	gtk_window_set_default_size(GTK_WINDOW(dlg), 860, 480);
	gtk_window_set_icon_name(GTK_WINDOW(dlg), "network-workgroup");

	GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(top), 6);
	GtkWidget* flt = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(flt), "Filter process, IP, port, or state...");
	GtkWidget* chk_tcp = gtk_check_button_new_with_label("TCP"); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_tcp), TRUE);
	GtkWidget* chk_udp = gtk_check_button_new_with_label("UDP"); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_udp), TRUE);
	GtkWidget* chk_lst = gtk_check_button_new_with_label("Show Listening"); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_lst), FALSE);
	GtkWidget* chk_dns = gtk_check_button_new_with_label("Resolve DNS"); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_dns), TRUE);
	GtkWidget* chk_p   = gtk_toggle_button_new_with_label("Pause");
	GtkWidget* exp_btn = gtk_button_new_with_label("Export CSV...");
	gtk_box_pack_start(GTK_BOX(top), flt, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_tcp, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_udp, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_lst, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_dns, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_p, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), exp_btn, FALSE, FALSE, 0);

	GtkListStore* st = gtk_list_store_new(7, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT, G_TYPE_STRING);
	GtkWidget* tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(st));
	g_object_unref(st);
	const char* cols[5] = {"Process (PID)", "Protocol", "State", "Local Address", "Remote Address"};
	int widths[5] = {185, 70, 115, 210, 230};
	for (int i = 0; i < 5; ++i) {
		GtkCellRenderer* rend = gtk_cell_renderer_text_new();
		GtkTreeViewColumn* c = gtk_tree_view_column_new_with_attributes(cols[i], rend, "text", i, nullptr);
		if (i == 2) {
			g_object_set(rend, "weight", PANGO_WEIGHT_BOLD, nullptr);
			gtk_tree_view_column_set_cell_data_func(c, rend, +[](GtkTreeViewColumn*, GtkCellRenderer* r, GtkTreeModel* m, GtkTreeIter* it, gpointer) {
				gchar* s = nullptr; gtk_tree_model_get(m, it, 2, &s, -1);
				const char* fg = "#94a3b8";
				if (s) {
					if (std::strcmp(s, "ESTABLISHED") == 0 || std::strcmp(s, "ACTIVE") == 0) fg = "#22c55e";
					else if (std::strcmp(s, "LISTEN") == 0) fg = "#38bdf8";
					else if (std::strcmp(s, "SYN_SENT") == 0 || std::strcmp(s, "SYN_RECV") == 0) fg = "#f59e0b";
					else if (std::strcmp(s, "CLOSE_WAIT") == 0 || std::strcmp(s, "FIN_WAIT1") == 0) fg = "#ef4444";
				}
				g_object_set(r, "foreground", fg, nullptr); g_free(s);
			}, nullptr, nullptr);
		}
		gtk_tree_view_column_set_resizable(c, TRUE);
		gtk_tree_view_column_set_fixed_width(c, widths[i]);
		gtk_tree_view_append_column(GTK_TREE_VIEW(tv), c);
	}
	gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(tv), 4);
	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(sc), tv);
	GtkWidget* stat_lbl = gtk_label_new("Scanning connections...");
	gtk_widget_set_halign(stat_lbl, GTK_ALIGN_START);
	gtk_widget_set_margin_start(stat_lbl, 8); gtk_widget_set_margin_bottom(stat_lbl, 4);

	GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	gtk_box_pack_start(GTK_BOX(area), top, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(area), sc, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(area), stat_lbl, FALSE, FALSE, 0);

	auto init_io = read_iface_net_bytes();
	struct NmCtx {
		GtkListStore* st; GtkWidget *tv, *flt, *ctcp, *cudp, *clst, *cdns, *cp, *stat_lbl;
		std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> prev_io;
		guint tid = 0; bool alive = true; bool menu_open = false;
	};
	auto ctx = std::make_shared<NmCtx>(NmCtx{st, tv, flt, chk_tcp, chk_udp, chk_lst, chk_dns, chk_p, stat_lbl, std::move(init_io), 0, true, false});

	auto refresh_fn = +[](gpointer p) -> gboolean {
		auto& c = *static_cast<std::shared_ptr<NmCtx>*>(p);
		if (!c->alive) { c->tid = 0; return G_SOURCE_REMOVE; }
		bool force_ui = (g_object_get_data(G_OBJECT(c->st), "force_ui") != nullptr);
		if (force_ui) g_object_set_data(G_OBJECT(c->st), "force_ui", nullptr);
		if (!force_ui && (c->menu_open || gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cp)))) return G_SOURCE_CONTINUE;
		static std::atomic<bool> scanning{false};
		if (scanning.exchange(true)) return G_SOURCE_CONTINUE;
		auto* wp = new std::shared_ptr<NmCtx>(c);
		std::thread([wp]() {
			auto rows = scan_network_connections();
			auto cur_io = read_iface_net_bytes();
			struct NmBatch { std::shared_ptr<NmCtx> c; std::vector<NetConnRow> rows; std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> io; };
			auto* nb = new NmBatch{std::move(*wp), std::move(rows), std::move(cur_io)};
			delete wp;
			g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
				std::unique_ptr<NmBatch> h(static_cast<NmBatch*>(d));
				scanning.store(false);
				auto& c = h->c;
				if (!c->alive || !GTK_IS_LIST_STORE(c->st)) return G_SOURCE_REMOVE;
		double saved_vscroll = 0.0;
		if (GtkWidget* sw = GTK_IS_TREE_VIEW(c->tv) ? gtk_widget_get_parent(c->tv) : nullptr; GTK_IS_SCROLLED_WINDOW(sw))
			if (GtkAdjustment* va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw))) saved_vscroll = gtk_adjustment_get_value(va);
		std::string sel_key;
		if (GTK_IS_TREE_VIEW(c->tv)) {
			GtkTreeIter sit; GtkTreeModel* sm = nullptr;
			if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(c->tv)), &sm, &sit)) {
				gchar *sl = nullptr, *sr = nullptr; gtk_tree_model_get(sm, &sit, 3, &sl, 6, &sr, -1);
				if (sl && sr) sel_key = std::string(sl) + "|" + sr;
				g_free(sl); g_free(sr);
			}
		}
		auto& rows = h->rows;
		auto& cur_io = h->io;
		std::vector<std::string> if_names;
		for (const auto& kv : cur_io) if_names.push_back(kv.first);
		std::sort(if_names.begin(), if_names.end());
		std::string if_summary;
		auto fmt_rate = [](uint64_t delta_b) -> std::string {
			char b[32];
			if (delta_b < 1024ULL) std::snprintf(b, sizeof(b), "%llu B/s", static_cast<unsigned long long>(delta_b));
			else if (delta_b < 1024ULL * 1024ULL) std::snprintf(b, sizeof(b), "%.1f KB/s", delta_b / 1024.0);
			else std::snprintf(b, sizeof(b), "%.2f MB/s", delta_b / (1024.0 * 1024.0));
			return b;
		};
		for (const auto& ifn : if_names) {
			auto [rx, tx] = cur_io[ifn];
			auto pit = c->prev_io.find(ifn);
			uint64_t rx_b = (pit != c->prev_io.end() && rx >= pit->second.first) ? (rx - pit->second.first) : 0ULL;
			uint64_t tx_b = (pit != c->prev_io.end() && tx >= pit->second.second) ? (tx - pit->second.second) : 0ULL;
			if (!if_summary.empty()) if_summary += "  •  ";
			if_summary += ifn + ": ↓" + fmt_rate(rx_b) + " ↑" + fmt_rate(tx_b);
		}
		c->prev_io = std::move(cur_io);
		bool show_tcp = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->ctcp));
		bool show_udp = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cudp));
		bool show_lst = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->clst));
		bool do_dns   = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cdns));
		std::string q = to_lower(gtk_entry_get_text(GTK_ENTRY(c->flt)));
		g_object_freeze_notify(G_OBJECT(c->st));
		gtk_list_store_clear(c->st);
		int shown = 0;
		for (const auto& r : rows) {
			bool is_tcp = (r.proto.rfind("TCP", 0) == 0);
			if ((is_tcp && !show_tcp) || (!is_tcp && !show_udp)) continue;
			if (!show_lst && r.state == "LISTEN") continue;
			std::string rem_disp = do_dns ? resolve_remote_endpoint_async(r.remote_ep) : r.remote_ep;
			if (!q.empty() && to_lower(r.proc).find(q) == std::string::npos &&
			    to_lower(rem_disp).find(q) == std::string::npos &&
			    to_lower(r.local_ep).find(q) == std::string::npos &&
			    to_lower(r.state).find(q) == std::string::npos) continue;
			GtkTreeIter it; gtk_list_store_append(c->st, &it);
			gtk_list_store_set(c->st, &it, 0, r.proc.c_str(), 1, r.proto.c_str(), 2, r.state.c_str(), 3, r.local_ep.c_str(), 4, rem_disp.c_str(), 5, static_cast<int>(r.pid), 6, r.remote_ep.c_str(), -1);
			if (!sel_key.empty() && (r.local_ep + "|" + r.remote_ep) == sel_key && GTK_IS_TREE_VIEW(c->tv))
				gtk_tree_selection_select_iter(gtk_tree_view_get_selection(GTK_TREE_VIEW(c->tv)), &it);
			++shown;
		}
		g_object_thaw_notify(G_OBJECT(c->st));
		if (GtkWidget* sw = GTK_IS_TREE_VIEW(c->tv) ? gtk_widget_get_parent(c->tv) : nullptr; GTK_IS_SCROLLED_WINDOW(sw))
			if (GtkAdjustment* va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw)))
				gtk_adjustment_set_value(va, std::min(saved_vscroll, std::max(0.0, gtk_adjustment_get_upper(va) - gtk_adjustment_get_page_size(va))));
		std::string status = "Connections: " + std::to_string(shown) + " / " + std::to_string(rows.size()) + (if_summary.empty() ? "" : ("   |   " + if_summary));
		gtk_label_set_text(GTK_LABEL(c->stat_lbl), status.c_str());
		return G_SOURCE_REMOVE;
		}, nb);
		}).detach();
		return G_SOURCE_CONTINUE;
	};
	auto* t_holder = new std::shared_ptr<NmCtx>(ctx);
	refresh_fn(t_holder);
	ctx->tid = g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, 1, refresh_fn, t_holder, [](gpointer p) { delete static_cast<std::shared_ptr<NmCtx>*>(p); });
	g_object_set_data(G_OBJECT(st), "ref_fn", reinterpret_cast<gpointer>(+refresh_fn));
	auto trig_now = +[](GtkWidget*, gpointer p) {
		if (!p) return;
		auto& c = *static_cast<std::shared_ptr<NmCtx>*>(p);
		if (!c || !c->alive || !GTK_IS_LIST_STORE(c->st)) return;
		g_object_set_data(G_OBJECT(c->st), "force_ui", GINT_TO_POINTER(1));
		if (auto fn = reinterpret_cast<gboolean(*)(gpointer)>(g_object_get_data(G_OBJECT(c->st), "ref_fn"))) fn(p);
	};
	g_signal_connect_data(flt, "search-changed", G_CALLBACK(trig_now), new std::shared_ptr<NmCtx>(ctx), [](gpointer p, GClosure*){ delete static_cast<std::shared_ptr<NmCtx>*>(p); }, static_cast<GConnectFlags>(0));
	for (GtkWidget* cb : {chk_tcp, chk_udp, chk_lst, chk_dns})
		g_signal_connect_data(cb, "toggled", G_CALLBACK(trig_now), new std::shared_ptr<NmCtx>(ctx), [](gpointer p, GClosure*){ delete static_cast<std::shared_ptr<NmCtx>*>(p); }, static_cast<GConnectFlags>(0));

	g_signal_connect_data(exp_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer p) {
		auto& c = *static_cast<std::shared_ptr<NmCtx>*>(p);
		GtkWidget* fc = gtk_file_chooser_dialog_new("Export Network Connections CSV", GTK_WINDOW(gtk_widget_get_toplevel(GTK_WIDGET(b))),
			GTK_FILE_CHOOSER_ACTION_SAVE, "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, nullptr);
		gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(fc), TRUE);
		gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(fc), "network_activity.csv");
		if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
			if (gchar* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc))) {
				std::ostringstream out; out << "Process,Protocol,State,Local Address,Remote Address\n";
				GtkTreeIter it; GtkTreeModel* m = GTK_TREE_MODEL(c->st);
				for (gboolean ok = gtk_tree_model_get_iter_first(m, &it); ok; ok = gtk_tree_model_iter_next(m, &it)) {
					gchar *c0=nullptr,*c1=nullptr,*c2=nullptr,*c3=nullptr,*c4=nullptr;
					gtk_tree_model_get(m, &it, 0, &c0, 1, &c1, 2, &c2, 3, &c3, 4, &c4, -1);
					out << "\"" << (c0?c0:"") << "\",\"" << (c1?c1:"") << "\",\"" << (c2?c2:"") << "\",\"" << (c3?c3:"") << "\",\"" << (c4?c4:"") << "\"\n";
					g_free(c0); g_free(c1); g_free(c2); g_free(c3); g_free(c4);
				}
				atomic_write_file(fn, out.str()); g_free(fn);
			}
		}
		gtk_widget_destroy(fc);
	})), new std::shared_ptr<NmCtx>(ctx), [](gpointer p, GClosure*) { delete static_cast<std::shared_ptr<NmCtx>*>(p); }, static_cast<GConnectFlags>(0));

	gtk_widget_add_events(tv, GDK_BUTTON_PRESS_MASK);
	g_signal_connect_data(tv, "button-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer p) -> gboolean {
		if (ev->type != GDK_BUTTON_PRESS || ev->button != 3) return FALSE;
		auto& c = *static_cast<std::shared_ptr<NmCtx>*>(p);
		GtkTreePath* tp = nullptr;
		if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(w), static_cast<gint>(ev->x), static_cast<gint>(ev->y), &tp, nullptr, nullptr, nullptr)) return FALSE;
		gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(w)), tp);
		GtkTreeIter it; GtkTreeModel* m = GTK_TREE_MODEL(c->st);
		gchar *pr = nullptr, *rem = nullptr; gint pid_v = 0;
		if (gtk_tree_model_get_iter(m, &it, tp)) gtk_tree_model_get(m, &it, 0, &pr, 6, &rem, 5, &pid_v, -1);
		gtk_tree_path_free(tp);
		std::string proc_s = pr ? pr : "", rem_s = rem ? rem : "";
		g_free(pr); g_free(rem);
		std::string proc_name = proc_s.substr(0, proc_s.find(" ("));
		GtkWidget* menu = create_self_unreffing_menu();
		auto add_mi = [&](const std::string& lbl, std::function<void()> fn) {
			GtkWidget* mi = gtk_menu_item_new_with_label(lbl.c_str());
			g_signal_connect_data(mi, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer d) { (*static_cast<std::function<void()>*>(d))(); }),
				new std::function<void()>(std::move(fn)), [](gpointer d, GClosure*) { delete static_cast<std::function<void()>*>(d); }, static_cast<GConnectFlags>(0));
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
		};
		if (!rem_s.empty()) add_mi("Copy Remote Address: " + rem_s, [rem_s]() { gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), rem_s.c_str(), -1); });
		if (!proc_name.empty()) add_mi("Filter by Process: " + proc_name, [c, proc_name]() { gtk_entry_set_text(GTK_ENTRY(c->flt), proc_name.c_str()); });
		if (pid_v > 1) {
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
			add_mi("Terminate Process (PID " + std::to_string(pid_v) + ")", [pid_v]() { kill(static_cast<pid_t>(pid_v), SIGTERM); });
		}
		c->menu_open = true;
		g_signal_connect_data(menu, "deactivate", G_CALLBACK(+[](GtkMenuShell*, gpointer d) {
			(*static_cast<std::shared_ptr<NmCtx>*>(d))->menu_open = false;
		}), new std::shared_ptr<NmCtx>(c), [](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<NmCtx>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_widget_show_all(menu);
		safe_popup_menu_at_pointer(menu, ev);
		return TRUE;
	})), new std::shared_ptr<NmCtx>(ctx), [](gpointer p, GClosure*) { delete static_cast<std::shared_ptr<NmCtx>*>(p); }, static_cast<GConnectFlags>(0));

	g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) { gtk_widget_destroy(GTK_WIDGET(d)); }), nullptr);
	g_signal_connect_data(dlg, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer p) {
		if (net_monitor_win_ref() == w) net_monitor_win_ref() = nullptr;
		auto& c = *static_cast<std::shared_ptr<NmCtx>*>(p);
		c->alive = false;
		if (c->tid) { g_source_remove(c->tid); c->tid = 0; }
	}), new std::shared_ptr<NmCtx>(ctx), [](gpointer p, GClosure*) { delete static_cast<std::shared_ptr<NmCtx>*>(p); }, static_cast<GConnectFlags>(0));
	gtk_widget_show_all(dlg);
}
