#include <obs-module.h>
#include <util/platform.h>
#include <util/threading.h>
#include <graphics/vec2.h>
#include <graphics/graphics.h>
#include <climits>
#include <cstdlib>
#include "plugin-macros.generated.h"
#include "libvisca-thread.hpp"
#include "libvisca.h"
#include <algorithm>
#include <atomic>
#include <string>
#ifdef _WIN32
#include <winsock.h>
#endif
#ifndef _WIN32
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#endif
#include <cstdio>
#include <cstring>

#define debug(...) // blog(LOG_INFO, __VA_ARGS__)

#define TH_FAIL 4

libvisca_thread::libvisca_thread()
{
	debug("libvisca_thread::libvisca_thread");
	iface = NULL;
	camera = NULL;
	data = NULL;
	pan_rsvd = 0;
	tilt_rsvd = 0;
	zoom_rsvd = 0;
	zoom_got = 0;
	fine_pan = 0;
	fine_tilt = 0;
	fine_ok = false;
	head_st = -1;
	head_st_ms = 0;
	head_ask_ns = 0;
	proto = 0;
	v2_pan = 0;
	v2_tilt = 0;
	prof_a = 80;  // 8 deg/s^2 until the tracker says otherwise
	prof_d = 140; // 14 deg/s^2
	prof_j = 60;  // 60 deg/s^3
	prof_changed = true;
	v2_set_ns_ms = 0;
	ptz_set_ms = 0;
	have_rep = false;
	last_rep = head_report{0, 0, 0, 0, 0, -1, -1, 0};
	pthread_mutex_init(&mutex, 0);
	pthread_mutex_init(&rep_mutex, 0);

	add_ref(); // release inside thread_main
	pthread_t thread;
	pthread_create(&thread, NULL, libvisca_thread::thread_main, (void *)this);
	pthread_detach(thread);
}

libvisca_thread::~libvisca_thread()
{
	if (iface) {
		VISCA_close(iface);
		bfree(iface);
	}
	if (camera)
		bfree(camera);
	if (data)
		obs_data_release(data);
	pthread_mutex_destroy(&mutex);
	pthread_mutex_destroy(&rep_mutex);
}

// libvisca waits for the camera's reply with a blocking recv() and no timeout. A single reply lost on
// the network would then block this thread forever and no further PTZ command would be sent.
// Give the socket a receive/send timeout so a lost reply is counted as a failure, which the loop
// below already answers with a reconnect. Also send each small command at once (no Nagle delay).
// The TCP context of libvisca starts with the socket handle.
static void tune_tcp_socket(struct _VISCA_interface *iface)
{
	if (!iface || !iface->ctx)
		return;
#ifdef _WIN32
	SOCKET fd = *(SOCKET *)iface->ctx;
	DWORD tv = 700;
	BOOL one = TRUE;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
#else
	int fd = *(int *)iface->ctx;
	struct timeval tv;
	tv.tv_sec = 0;
	tv.tv_usec = 700000;
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#endif
}

// A reply that comes after the plugin stopped waiting (the 700 ms above) stays in the connection, and would be read as
// the answer to the next request; from then on every answer would be one exchange old, and each further late reply
// would add one more. The head's clock in the angle reports would then be fitted to answers that are already old,
// so every angle would be stamped late by that much. On the church PC this went on for three hours after a few late
// replies: the head's angles were about 150 ms old, the automatic calibration measured a video delay of 0 ms, and the
// camera overshot. So before each request, whatever is still waiting in the connection is read and thrown away:
// every answer belongs to the request just sent.
static std::atomic<long> stale_bytes_dropped{0}, stale_drops{0}, late_reports{0};

static int drain_socket(struct _VISCA_interface *iface)
{
	if (!iface || !iface->ctx)
		return 0;
#ifdef _WIN32
	SOCKET fd = *(SOCKET *)iface->ctx;
#else
	int fd = *(int *)iface->ctx;
#endif
	int total = 0;
	for (int k = 0; k < 64; k++) {
		fd_set rf;
		FD_ZERO(&rf);
		FD_SET(fd, &rf);
		struct timeval tv;
		tv.tv_sec = 0;
		tv.tv_usec = 0;
		if (select((int)fd + 1, &rf, NULL, NULL, &tv) <= 0)
			break;
		char b[256];
		const int n = (int)recv(fd, b, sizeof b, 0);
		if (n <= 0)
			break; // closed or failed: the request that follows fails, and the link reconnects
		total += n;
	}
	if (total > 0) {
		stale_bytes_dropped += total;
		stale_drops++;
	}
	return total;
}

// The connection to the camera is the plugin's own, carried to libvisca through its callback table, so that opening it
// has a time limit. libvisca's own VISCA_open_tcp connects with no limit (up to about 20 s on Windows when nothing is
// at the address) and looks the name up again each time. The context starts with the socket, as libvisca's does
// (tune_tcp_socket and drain_socket read it).
struct own_tcp_ctx
{
#ifdef _WIN32
	SOCKET fd;
#else
	int fd;
#endif
	uint64_t reply_by_ns; // 0, or: a reply is waited for no longer than until this moment (see V2_REPLY_WAIT_MS)
};

// How long the "speeds and angle report" exchange waits for the head's reply. The head eases to a stop by itself when
// no speeds reach it for 0.6 s (its V2_DEADMAN_MS). The wait used to be the socket's 700 ms: one reply held up on the
// Wi-Fi and the plugin sent nothing for 0.7 s, so the head ran on at its last speed until its own stop timer braked
// it, and the tracker's easing for a head it cannot see (x70-v2.cpp, BLIND_AFTER_S) never reached the head (13 Dec
// 2026: 4 degrees travelled in such a spell). With 200 ms the speeds keep reaching the head five times a second
// while replies are held up, so it does what the tracker asks. A reply that comes later than this is not lost: a
// later exchange reads it and files it under the time the head measured it (v2_exchange), and with requests under
// 0.25 s apart the head's path through such a spell is known afterwards without a hole (x70::head_history, GAP_S).
#define V2_REPLY_WAIT_MS 200

static int own_tcp_write(struct _VISCA_interface *iface, const void *buf, int length)
{
	if (!iface || !iface->ctx)
		return -1;
	drain_socket(iface);
	return (int)send(((own_tcp_ctx *)iface->ctx)->fd, (const char *)buf, length, 0);
}

static int own_tcp_read(struct _VISCA_interface *iface, void *buf, int length)
{
	if (!iface || !iface->ctx)
		return -1;
	auto *ctx = (own_tcp_ctx *)iface->ctx;
	if (ctx->reply_by_ns) {
		const uint64_t now = os_gettime_ns();
		const uint64_t left_us = now < ctx->reply_by_ns ? (ctx->reply_by_ns - now) / 1000ULL : 0;
		fd_set rf;
		FD_ZERO(&rf);
		FD_SET(ctx->fd, &rf);
		struct timeval tv;
		tv.tv_sec = (long)(left_us / 1000000ULL);
		tv.tv_usec = (long)(left_us % 1000000ULL);
		if (select((int)ctx->fd + 1, &rf, NULL, NULL, &tv) <= 0)
			return -1; // nothing within the wait
	}
	return (int)recv(ctx->fd, (char *)buf, length, 0);
}

static int own_tcp_close(struct _VISCA_interface *iface)
{
	if (!iface || !iface->ctx)
		return VISCA_FAILURE;
	auto *ctx = (own_tcp_ctx *)iface->ctx;
#ifdef _WIN32
	closesocket(ctx->fd);
#else
	close(ctx->fd);
#endif
	delete ctx;
	iface->ctx = NULL;
	return VISCA_SUCCESS;
}

static const VISCA_callback_t own_tcp_callback = {own_tcp_write, own_tcp_read, NULL, NULL, own_tcp_close};

static void set_reply_wait(struct _VISCA_interface *iface, int ms)
{
	if (iface && iface->ctx && iface->callback == &own_tcp_callback)
		((own_tcp_ctx *)iface->ctx)->reply_by_ns = ms > 0 ? os_gettime_ns() + (uint64_t)ms * 1000000ULL : 0;
}

// Opens the connection to address:port (a name such as x70head.local, or numbers), waiting at most timeout_ms for the
// camera to answer. False with why set when it did not.
static bool open_tcp_timed(struct _VISCA_interface *iface, const std::string &address, int port, int timeout_ms,
			   std::string &why)
{
	struct hostent *he = gethostbyname(address.c_str());
	if (!he || he->h_addrtype != AF_INET || !he->h_addr_list || !he->h_addr_list[0]) {
		why = "the name was not found";
		return false;
	}
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((unsigned short)port);
	memcpy(&sa.sin_addr, he->h_addr_list[0], 4);
	struct timeval tv;
	tv.tv_sec = timeout_ms / 1000;
	tv.tv_usec = (timeout_ms % 1000) * 1000;
#ifdef _WIN32
	SOCKET fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd == INVALID_SOCKET) {
		why = "no socket";
		return false;
	}
	u_long nb = 1;
	ioctlsocket(fd, FIONBIO, &nb);
	bool ok = connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0;
	if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
		fd_set w, e;
		FD_ZERO(&w);
		FD_ZERO(&e);
		FD_SET(fd, &w);
		FD_SET(fd, &e);
		ok = select(0, NULL, &w, &e, &tv) > 0 && FD_ISSET(fd, &w) && !FD_ISSET(fd, &e);
	}
	nb = 0;
	ioctlsocket(fd, FIONBIO, &nb);
	if (!ok) {
		closesocket(fd);
#else
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		why = "no socket";
		return false;
	}
	const int fl = fcntl(fd, F_GETFL, 0);
	fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	bool ok = connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0;
	if (!ok && errno == EINPROGRESS) {
		fd_set w;
		FD_ZERO(&w);
		FD_SET(fd, &w);
		if (select(fd + 1, NULL, &w, NULL, &tv) > 0) {
			int err = 0;
			socklen_t len = sizeof(err);
			ok = getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
		}
	}
	fcntl(fd, F_SETFL, fl);
	if (!ok) {
		close(fd);
#endif
		why = "nothing answered within " + std::to_string(timeout_ms) + " ms";
		return false;
	}
	auto *ctx = new own_tcp_ctx;
	ctx->fd = fd;
	ctx->reply_by_ns = 0;
	iface->callback = &own_tcp_callback;
	iface->ctx = ctx;
	iface->address = 0;
	iface->broadcast = 0;
	return true;
}

void libvisca_thread::log_stale_drops()
{
	const long n = stale_drops.exchange(0);
	const long bytes = stale_bytes_dropped.exchange(0);
	if (n > 0)
		blog(LOG_INFO,
		     "camera link: %ld late %s (%ld bytes) came after the plugin had stopped waiting; thrown away, so "
		     "every answer is the one to the request just sent",
		     n, n == 1 ? "reply" : "replies", bytes);
	const long late = late_reports.exchange(0);
	if (late > 0)
		blog(LOG_INFO,
		     "camera link: %ld angle %s came late, behind a reply that was held up; kept, under the time the head "
		     "measured %s",
		     late, late == 1 ? "report" : "reports", late == 1 ? "it" : "them");
}

void libvisca_thread::thread_connect()
{
	// The address is copied under the lock and the lock let go before connecting. Finding the head's name and
	// opening the connection can take seconds (a ".local" name nobody answers, or an address with nothing there:
	// up to about 20 s on Windows), and set_config waits for this lock on OBS's video thread: every change of a
	// filter setting (Manual / Automatic, ...) froze all of OBS's video until the try ended (build 89, at home
	// without the head).
	pthread_mutex_lock(&mutex);
	const std::string address = data ? obs_data_get_string(data, "address") : "";
	const int port = data ? (int)obs_data_get_int(data, "port") : 0;
	const long gen_used = config_gen;
	pthread_mutex_unlock(&mutex);

	auto *iface_new = (struct _VISCA_interface *)bzalloc(sizeof(struct _VISCA_interface));
	debug("libvisca_thread::thread_connect connecting to address=%s port=%d...", address.c_str(), port);
	std::string why;
	if (address.empty() || !open_tcp_timed(iface_new, address, port, 1500, why)) {
		blog(LOG_ERROR, "failed to connect %s:%d%s%s", address.c_str(), port, why.empty() ? "" : ": ",
		     why.c_str());
		bfree(iface_new);
		iface_new = NULL;
	}
	debug("libvisca_thread::thread_connect connected.");
	if (!iface_new) {
		os_atomic_set_long(&link_state, 0);
		// The connection in use (if there is one) carries on: it may still answer, and then the link is up again
		// (link_answers). Only with no connection at all wait here, so as not to retry in a tight loop; with one,
		// waiting would only stop the head being driven.
		if (!iface)
			os_sleep_ms(500);
		return;
	}
	tune_tcp_socket(iface_new);

	if (iface) {
		VISCA_close(iface);
		bfree(iface);
	}
	iface = iface_new;
	if (!camera)
		camera = (VISCACamera_t *)bzalloc(sizeof(VISCACamera_t));
	pthread_mutex_lock(&mutex);
	if (config_gen == gen_used) // a new address that came while connecting is tried next
		data_changed = false;
	pthread_mutex_unlock(&mutex);

	os_atomic_set_long(&link_state, 0);
	debug("libvisca_thread::thread_connect sending VISCA_clear...");
	camera->address = 1;
	VISCA_clear(iface, camera);
	// An X70 head says so in its answer to the version question, and then takes speeds as exact numbers instead of
	// the 24 steps of the standard command. Any other camera gets the standard command.
	// A lost reply must not turn an X70 head into a standard camera for the rest of the service: ask up to three
	// times, and once a head at this address has said it is an X70 head, it stays one until a reply names
	// another model.
	bool answered = false;
	for (int i = 0; i < 3 && !answered; i++)
		answered = VISCA_get_camera_info(iface, camera) == VISCA_SUCCESS && iface->type != VISCA_RESPONSE_ERROR;
	const std::string where = address + ":" + std::to_string(port);
	if (answered) {
		fine_ok = camera->model == 0x5870;
		x70_at = fine_ok ? where : std::string();
	} else {
		fine_ok = x70_at == where;
	}
	os_atomic_set_long(&head_st, -1);
	// An X70 head with protocol 2 (firmware of Dec 2026 on) answers the protocol question with 2: degrees per second, its own S-curve, and angle
	// reports. Older heads do not know the question and keep the exact-speed command.
	long pr = 0;
	bool proto_lost = false;
	if (fine_ok) {
		int v = -1;
		for (int i = 0; i < 3 && v < 0; i++)
			v = ask_protocol();
		// No answer at all is not "an older head" (that one answers that it does not know the question): the
		// answers were lost on a slow Wi-Fi spell. Taking it for an older head kept the camera on the older law, with
		// its 3 s stop timer and no session log, until the next reconnect, which a healthy link never makes. So the
		// link stays down and asks again in 2 s, keeping what this address said before (a head that spoke protocol 2
		// is put back up by its first good exchange).
		if (v >= 2)
			v2_at = where;
		else if (v == 0 && v2_at == where)
			v2_at.clear();
		proto_lost = v < 0;
		pr = v >= 2 || (proto_lost && v2_at == where) ? 2 : 1;
	}
	os_atomic_set_long(&proto, pr);
	// up only now, with the protocol known: otherwise the tracker could take a head that is back for an older one
	// for a moment after a reconnect. With the protocol answer lost, the link stays down and connects again in 2 s
	// (and link_answers() does not put an X70 head without protocol 2 up), so the question is asked again.
	os_atomic_set_long(&link_state, answered && !proto_lost ? 1 : 0);
	os_atomic_set_bool(&prof_changed, true);
	clock_offsets.clear();
	if (connected_once) {
		pthread_mutex_lock(&rep_mutex);
		st_reconnects++;
		pthread_mutex_unlock(&rep_mutex);
	}
	connected_once = true;
	blog(LOG_INFO, "camera link: %s%s",
	     pr >= 2   ? "X70 head, protocol 2 (degrees per second, angle reports)"
	     : fine_ok ? "X70 head, fine speed control"
		       : "standard speed steps",
	     !answered    ? " (no answer to the version question; kept what this address was before)"
	     : proto_lost ? " (no answer to the protocol question: asking again in 2 s)"
			  : "");
	debug("libvisca_thread::thread_connect exiting successfully");
}

void *libvisca_thread::thread_main(void *data)
{
	auto *visca = (libvisca_thread *)data;

	// add_ref() was called just before creating this thread.

	visca->thread_loop();

	visca->release();

	return NULL;
}

static inline bool send_pantilt(struct _VISCA_interface *iface, struct _VISCA_camera *camera, int pan, int tilt,
				int retry = 0)
{
	debug("send_pantilt moving pan=%d tilt=%d", pan, tilt);
	int pan_a = abs(pan);
	int tilt_a = abs(tilt);
	if (pan_a > 127)
		pan_a = 127;
	if (tilt_a > 127)
		tilt_a = 127;

	uint32_t res = VISCA_SUCCESS;
	if (tilt < 0 && pan < 0) // 1=up, 1=left
		res = VISCA_set_pantilt_upleft(iface, camera, pan_a, tilt_a);
	else if (tilt < 0 && pan == 0) // 1=up
		res = VISCA_set_pantilt_up(iface, camera, pan_a, tilt_a);
	else if (tilt < 0 && pan > 0) // 1=up, 2=right
		res = VISCA_set_pantilt_upright(iface, camera, pan_a, tilt_a);
	else if (tilt == 0 && pan < 0) // 1=left
		res = VISCA_set_pantilt_left(iface, camera, pan_a, tilt_a);
	else if (tilt == 0 && pan == 0)
		res = VISCA_set_pantilt_stop(iface, camera, pan_a, tilt_a);
	else if (tilt == 0 && pan > 0) // 2=right
		res = VISCA_set_pantilt_right(iface, camera, pan_a, tilt_a);
	else if (tilt > 0 && pan < 0) // 2=down, 1=left
		res = VISCA_set_pantilt_downleft(iface, camera, pan_a, tilt_a);
	else if (tilt > 0 && pan == 0) // 2=down
		res = VISCA_set_pantilt_down(iface, camera, pan_a, tilt_a);
	else if (tilt > 0 && pan > 0)
		res = VISCA_set_pantilt_downright(iface, camera, pan_a, tilt_a);

	if (res != VISCA_SUCCESS)
		return false;

	if (iface->type == VISCA_RESPONSE_ERROR && retry < 3) {
		blog(LOG_INFO, "send_pantilt(%d, %d): retrying (%d)", pan, tilt, retry);
		return send_pantilt(iface, camera, pan, tilt, retry + 1);
	}

	return true;
}

extern "C" {
void _VISCA_init_packet(VISCAPacket_t *packet);
void _VISCA_append_byte(VISCAPacket_t *packet, unsigned char byte);
uint32_t _VISCA_send_packet_with_reply(VISCAInterface_t *iface, VISCACamera_t *camera, VISCAPacket_t *packet);
uint32_t _VISCA_send_packet(VISCAInterface_t *iface, VISCACamera_t *camera, VISCAPacket_t *packet);
uint32_t _VISCA_get_reply(VISCAInterface_t *iface, VISCACamera_t *camera);
}

// Pan and tilt speed as exact numbers (hundredths of the speed-table unit, signed): 8x 01 06 7E pppp tttt FF, each
// value as four half-bytes. Understood by the X70 head only.
static inline bool send_pantilt_fine(struct _VISCA_interface *iface, struct _VISCA_camera *camera, long pan, long tilt)
{
	pan = std::max(-32000L, std::min(32000L, pan));
	tilt = std::max(-32000L, std::min(32000L, tilt));
	const unsigned p = (unsigned)(pan & 0xFFFF), t = (unsigned)(tilt & 0xFFFF);
	VISCAPacket_t packet;
	_VISCA_init_packet(&packet);
	_VISCA_append_byte(&packet, 0x01);
	_VISCA_append_byte(&packet, 0x06);
	_VISCA_append_byte(&packet, 0x7E);
	for (int sh = 12; sh >= 0; sh -= 4)
		_VISCA_append_byte(&packet, (unsigned char)((p >> sh) & 0x0F));
	for (int sh = 12; sh >= 0; sh -= 4)
		_VISCA_append_byte(&packet, (unsigned char)((t >> sh) & 0x0F));
	return _VISCA_send_packet_with_reply(iface, camera, &packet) == VISCA_SUCCESS;
}

static inline bool send_zoom(struct _VISCA_interface *iface, struct _VISCA_camera *camera, int zoom, int retry = 0)
{
	debug("send_zoom moving zoom=%d", zoom);
	uint32_t res;
	int zoom_a = std::abs(zoom);
	if (zoom_a > 7)
		zoom_a = 7;
	// zoom>0 : wide
	if (zoom > 0)
		res = VISCA_set_zoom_wide_speed(iface, camera, zoom_a);
	else if (zoom < 0)
		res = VISCA_set_zoom_tele_speed(iface, camera, zoom_a);
	else
		res = VISCA_set_zoom_stop(iface, camera);

	if (res != VISCA_SUCCESS)
		return false;

	if (iface->type == VISCA_RESPONSE_ERROR && retry < 3) {
		blog(LOG_INFO, "send_zoom(%d): retrying (%d)", zoom, retry);
		return send_zoom(iface, camera, zoom, retry + 1);
	}

	return true;
}

// The X70 head answers 8x 09 7E 01 FF with 90 50 0p 0t FF: whether each axis obeys the tracker right now.
void libvisca_thread::ask_head_state()
{
	VISCAPacket_t packet;
	_VISCA_init_packet(&packet);
	_VISCA_append_byte(&packet, 0x09);
	_VISCA_append_byte(&packet, 0x7E);
	_VISCA_append_byte(&packet, 0x01);
	if (_VISCA_send_packet_with_reply(iface, camera, &packet) != VISCA_SUCCESS)
		return;
	if (iface->type != VISCA_RESPONSE_COMPLETED || iface->bytes < 5) {
		os_atomic_set_long(&head_st, -1); // an older head: does not know the question
		return;
	}
	os_atomic_set_long(&head_st, (long)((iface->ibuf[2] & 15) | (iface->ibuf[3] & 15) << 4));
	os_atomic_set_long(&head_st_ms, (long)(os_gettime_ns() / 1000000ULL));
}

// 8x 09 7E 00 FF -> 90 50 0v FF. -1 when the head does not answer it (an older head says "not supported").
int libvisca_thread::ask_protocol()
{
	VISCAPacket_t packet;
	_VISCA_init_packet(&packet);
	_VISCA_append_byte(&packet, 0x09);
	_VISCA_append_byte(&packet, 0x7E);
	_VISCA_append_byte(&packet, 0x00);
	if (_VISCA_send_packet_with_reply(iface, camera, &packet) != VISCA_SUCCESS)
		return -1;
	if (iface->type == VISCA_RESPONSE_ERROR)
		return 0; // "not supported": an older head
	// Only the answer's own shape (90 5y 0p FF) counts. VISCA over TCP has no sequence numbers: after a slow spell,
	// a late reply to an earlier request (the 10-byte camera information, a 3-byte completion) arrives here, and
	// read as the answer it took a protocol-2 head for an older one for the rest of the connection.
	if (iface->type == VISCA_RESPONSE_COMPLETED && iface->bytes == 4 && (iface->ibuf[1] & 0xF0) == 0x50)
		return iface->ibuf[2] & 15;
	return -1; // a late answer to an earlier request: not this one
}

static void append_nibbles(VISCAPacket_t *packet, uint32_t v, int halves)
{
	for (int sh = 4 * (halves - 1); sh >= 0; sh -= 4)
		_VISCA_append_byte(packet, (unsigned char)((v >> sh) & 0x0F));
}

static uint32_t read_nibbles(const unsigned char *b, int halves)
{
	uint32_t v = 0;
	for (int i = 0; i < halves; i++)
		v = (v << 4) | (b[i] & 15);
	return v;
}

// 8x 01 7E 03 aaaa dddd jjjj FF: the head's profile for tracking moves.
bool libvisca_thread::v2_send_profile()
{
	VISCAPacket_t packet;
	_VISCA_init_packet(&packet);
	_VISCA_append_byte(&packet, 0x01);
	_VISCA_append_byte(&packet, 0x7E);
	_VISCA_append_byte(&packet, 0x03);
	append_nibbles(&packet, (uint32_t)os_atomic_load_long(&prof_a), 4);
	append_nibbles(&packet, (uint32_t)os_atomic_load_long(&prof_d), 4);
	append_nibbles(&packet, (uint32_t)os_atomic_load_long(&prof_j), 4);
	return _VISCA_send_packet_with_reply(iface, camera, &packet) == VISCA_SUCCESS;
}

// 8x 01 7E 04 ii l d cc pp ff n www ddd bb FF: what the tracker is doing (x70-status.hpp), for the head's phone pages:
// status id, colour level, direction (1 left, 2 right), countdown s (255 none), progress % (255 none), flags (1
// calibrated, 2 delay known, 4 gear play known, 8 automatic, 16 tilt moving), people in view, picture width in tenths
// of a degree, video delay in ms, pan gear play in hundredths of a degree; half-bytes. Sent when it changes and once
// a second.
void libvisca_thread::v2_send_status_if_due()
{
	const uint64_t now = os_gettime_ns();
	pthread_mutex_lock(&rep_mutex);
	const bool due = trk_changed || now - trk_sent_ns > 1000000000ULL;
	const tracker_status st = trk_st;
	trk_changed = false;
	pthread_mutex_unlock(&rep_mutex);
	if (!due)
		return;
	trk_sent_ns = now;
	VISCAPacket_t packet;
	_VISCA_init_packet(&packet);
	_VISCA_append_byte(&packet, 0x01);
	_VISCA_append_byte(&packet, 0x7E);
	_VISCA_append_byte(&packet, 0x04);
	append_nibbles(&packet, st.id, 2);
	append_nibbles(&packet, st.level, 1);
	append_nibbles(&packet, st.dir, 1);
	append_nibbles(&packet, st.countdown, 2);
	append_nibbles(&packet, st.progress, 2);
	append_nibbles(&packet, st.flags, 2);
	append_nibbles(&packet, st.people, 1);
	append_nibbles(&packet, st.width10, 3);
	append_nibbles(&packet, st.delay_ms, 3);
	append_nibbles(&packet, st.play100, 2);
	// the same short wait as the exchange: a held-up reply to this must not starve the head of speeds either (a late
	// one is read, and passed over, by the next exchange)
	set_reply_wait(iface, V2_REPLY_WAIT_MS);
	_VISCA_send_packet_with_reply(iface, camera, &packet);
	set_reply_wait(iface, 0);
}

// 8x 09 7E 03 pppp tttt FF: the wanted speeds out, and in the same exchange the head's angle report (or, without
// speeds, 8x 09 7E 02 FF: the report only, while the older law drives the head with its own command):
// 90 50, pan, tilt (8 half-bytes, thousandths of a degree), pan and tilt speed (4 half-bytes, hundredths of a degree per
// second), the two "do you obey" states, the head's millisecond clock (8 half-bytes), flags, FF.
bool libvisca_thread::v2_exchange(bool with_speeds)
{
	VISCAPacket_t packet;
	_VISCA_init_packet(&packet);
	_VISCA_append_byte(&packet, 0x09);
	_VISCA_append_byte(&packet, 0x7E);
	if (with_speeds) {
		_VISCA_append_byte(&packet, 0x03);
		append_nibbles(&packet, (uint32_t)(uint16_t)(int16_t)os_atomic_load_long(&v2_pan), 4);
		append_nibbles(&packet, (uint32_t)(uint16_t)(int16_t)os_atomic_load_long(&v2_tilt), 4);
	} else {
		_VISCA_append_byte(&packet, 0x02);
	}
	const double t_tx = (double)os_gettime_ns() * 1e-9;
	set_reply_wait(iface, V2_REPLY_WAIT_MS);
	if (_VISCA_send_packet(iface, camera, &packet) != VISCA_SUCCESS) {
		set_reply_wait(iface, 0);
		pthread_mutex_lock(&rep_mutex);
		st_failures++;
		pthread_mutex_unlock(&rep_mutex);
		return false;
	}
	// VISCA over TCP has no numbers on its replies, and TCP hands them over in order. When one reply is held up on the
	// Wi-Fi (the head sends it again after a second or more), the plugin has meanwhile stopped waiting and asked
	// again, and what then arrives first is the old reply, with the angle of a second ago. So each reply is filed
	// under the time the head measured it (its own clock, below), never under the time it arrived, and reading goes
	// on until the reply to this request comes or the wait is over. Before, the old reply was taken for the answer
	// and, being "too old to be right", stamped with the present time: for one report the camera seemed to be where
	// it had been 1.2 s earlier (13 Dec 2026, 14:28: off by 3.8 degrees, the person placed 3.8 degrees wrong, the
	// camera sent after them, every tracked box shifted by about 540 px).
	bool answered = false, fresh = false;
	for (int k = 0; k < 64 && !fresh; k++) {
		if (_VISCA_get_reply(iface, camera) != VISCA_SUCCESS)
			break;
		answered = true;
		if (iface->type != VISCA_RESPONSE_COMPLETED || iface->bytes < 38)
			continue; // not a report: the late reply to another message, or an error (not with protocol 2)
		const double t_rx = (double)os_gettime_ns() * 1e-9;
		const unsigned char *b = iface->ibuf + 2;
		head_report r;
		r.pan = (float)(int32_t)read_nibbles(b, 8) * 0.001f;
		r.tilt = (float)(int32_t)read_nibbles(b + 8, 8) * 0.001f;
		r.vpan = (float)(int16_t)read_nibbles(b + 16, 4) * 0.01f;
		r.vtilt = (float)(int16_t)read_nibbles(b + 20, 4) * 0.01f;
		r.st_pan = b[24] & 15;
		r.st_tilt = b[25] & 15;
		const uint32_t head_ms = read_nibbles(b + 26, 8);
		r.flags = b[34] & 15;
		// Clock: the head measured the angle when it answered. Its clock plus the smallest offset seen over the last
		// 10 s gives that moment in the plugin's clock to about a millisecond (more exact than half the round trip).
		// A reply that was held up has a larger offset, so it never sets the smallest and is placed where it belongs.
		const double off = t_rx - head_ms * 0.001;
		if (!clock_offsets.empty() && std::fabs(off - clock_offsets.back().second) > 5.0)
			clock_offsets.clear(); // the head restarted (its clock began again)
		clock_offsets.push_back({t_rx, off});
		while (!clock_offsets.empty() && t_rx - clock_offsets.front().first > 10.0)
			clock_offsets.pop_front();
		double off_min = off;
		for (const auto &o : clock_offsets)
			off_min = (std::min)(off_min, o.second);
		r.t = head_ms * 0.001 + off_min;
		// measured before this request was sent: the reply to an earlier one
		fresh = r.t >= t_tx - 0.010;
		pthread_mutex_lock(&rep_mutex);
		if (fresh) {
			const float rtt = (float)((t_rx - t_tx) * 1000.0);
			st_exchanges++;
			st_rtt_hist[(std::min)(255, (int)(rtt / 2.0f))]++;
			st_rtt_max = (std::max)(st_rtt_max, rtt);
		}
		if (!have_rep || r.t > last_rep.t) { // (the brain's history wants them in order of time too)
			reports.push_back(r);
			if (reports.size() > 400)
				reports.erase(reports.begin());
			last_rep = r;
			have_rep = true;
		}
		pthread_mutex_unlock(&rep_mutex);
		if (!fresh)
			late_reports++;
		os_atomic_set_long(&head_st, (long)(r.st_pan | r.st_tilt << 4));
		os_atomic_set_long(&head_st_ms, (long)(os_gettime_ns() / 1000000ULL));
	}
	set_reply_wait(iface, 0);
	if (!answered) {
		pthread_mutex_lock(&rep_mutex);
		st_failures++;
		pthread_mutex_unlock(&rep_mutex);
	}
	// answered at all = the link works, if slowly: no reason to make the connection again
	return answered;
}

void libvisca_thread::link_answers()
{
	// The connection in use answered, so the camera is there. This puts the link back up when it was marked down
	// although that connection carried on: on 6 Dec 2026 a new connection could not be opened during a slow Wi-Fi
	// spell, the plugin kept driving the head on the old one (the camera followed him), and the dock said "No camera
	// connection" for 16 minutes. Not for an X70 head that has not said it speaks protocol 2: that one is asked
	// again (a new connection every 2 s while the link is down), so it is not left on the older protocol.
	if (os_atomic_load_long(&link_state) != 0)
		return;
	if (os_atomic_load_long(&proto) >= 2 || !fine_ok)
		os_atomic_set_long(&link_state, 1);
}

void libvisca_thread::thread_loop()
{
	int pan_prev = INT_MIN, tilt_prev = INT_MIN, zoom_prev = INT_MIN;
	// Unanswered time in a row, in ms: a request given up after the socket's 700 ms counts 700, as does one that
	// fails at once (the connection is gone); an exchange given up after its shorter wait counts that wait. Past
	// TH_FAIL * 700 the connection is made again: on the fifth failure, or after about 3 s of unanswered exchanges,
	// as before the wait was shortened.
	int fail_ms = 0;
	uint64_t pantilt_sent_ns = 0;
	uint64_t connect_ns = 0;

	while (get_ref() > 1) {
		// While the camera does not answer, try again every 2 s on our own. Before, only a failed movement command
		// led to a new try, so a link lost while the tracker was not moving the camera (he stood still, or was lost)
		// stayed down after the head was back, until something moved it (6 Dec 2026: until LOCK was pressed).
		const bool retry = os_atomic_load_long(&link_state) == 0 &&
				   os_gettime_ns() - connect_ns > 2000000000ULL;
		if (data_changed || fail_ms > TH_FAIL * 700 || retry) {
			thread_connect();
			connect_ns = os_gettime_ns();
			fail_ms = 0;
			pan_prev = INT_MIN;
			tilt_prev = INT_MIN;
			zoom_prev = INT_MIN;
		}
		if (!iface) {
			os_sleep_ms(50);
			continue;
		}
		// Protocol 2 drives while the new path is setting speeds (it does so on every tick once the camera is
		// calibrated); before that, the older law below drives with its own command and the head's angle is still read.
		const long now_ms = (long)(os_gettime_ns() / 1000000ULL);
		const bool v2_driving = os_atomic_load_long(&proto) >= 2 &&
					(int32_t)((uint32_t)now_ms - (uint32_t)os_atomic_load_long(&v2_set_ns_ms)) <
						500;
		if (v2_driving) {
			// Protocol 2: about 40 exchanges a second, each sending the wanted speeds and bringing back the angle. The
			// head brakes to a stop by itself if these stop for 0.6 s.
			const uint64_t cycle_start = os_gettime_ns();
			bool ok = true;
			if (os_atomic_set_bool(&prof_changed, false))
				ok = v2_send_profile();
			ok = ok && v2_exchange(true);
			if (ok) {
				fail_ms = 0;
				link_answers();
			} else {
				fail_ms += os_gettime_ns() - cycle_start < V2_REPLY_WAIT_MS * 500000ULL
						   ? 700
						   : V2_REPLY_WAIT_MS;
			}
			if (os_atomic_set_bool(&preset_changed, false)) {
				VISCA_memory_recall(iface, camera, preset_rsvd);
			}
			if (ok)
				v2_send_status_if_due();
			const uint64_t spent = os_gettime_ns() - cycle_start;
			if (spent < 25000000ULL)
				os_sleep_ms((uint32_t)((25000000ULL - spent) / 1000000ULL));
			continue;
		}
		int pan = os_atomic_load_long(&pan_rsvd);
		int tilt = os_atomic_load_long(&tilt_rsvd);
		int zoom = os_atomic_load_long(&zoom_rsvd);
		bool ptz_changed = false;
		// While the camera is being driven, repeat the command a few times per second so that the
		// device can stop by itself if this program or the network goes away.
		if (fine_ok) {
			// exact speeds; at most 25 a second, which is plenty for a head that eases every change
			pan = os_atomic_load_long(&fine_pan);
			tilt = os_atomic_load_long(&fine_tilt);
		}
		// Repeat only what the tracking still asks for. The older law sets the speeds on every picture; when it
		// stops (no pictures reach the filter: a frozen capture, the filter switched off, OBS stalled), send one stop
		// instead of repeating the last speed for ever: the repeats below kept the head's own 3 s deadman from ever
		// firing, so the camera kept turning until a limit or the joystick.
		if ((pan != 0 || tilt != 0) &&
		    (int32_t)((uint32_t)now_ms - (uint32_t)os_atomic_load_long(&ptz_set_ms)) > 500)
			pan = tilt = 0;
		bool keepalive = (pan != 0 || tilt != 0) && os_gettime_ns() - pantilt_sent_ns > 400000000ULL;
		const bool may_send = !fine_ok || os_gettime_ns() - pantilt_sent_ns > 40000000ULL ||
				      (pan == 0 && tilt == 0);
		if ((pan != pan_prev || tilt != tilt_prev || keepalive) && may_send) {
			if (fine_ok ? send_pantilt_fine(iface, camera, pan, tilt)
				    : send_pantilt(iface, camera, pan, tilt)) {
				pantilt_sent_ns = os_gettime_ns();
				pan_prev = pan;
				tilt_prev = tilt;
				ptz_changed = true;
				fail_ms = 0;
				link_answers();
			} else {
				fail_ms += 700;
			}
		}
		if (zoom != zoom_prev) {
			if (send_zoom(iface, camera, zoom)) {
				zoom_prev = zoom;
				ptz_changed = true;
				fail_ms = 0;
				link_answers();
			} else {
				fail_ms += 700;
			}
		}

		if (os_atomic_set_bool(&preset_changed, false)) {
			os_sleep_ms(48);
			debug("libvisca_thread::thread_loop recall preset=%d", (int)preset_rsvd);
			VISCA_memory_recall(iface, camera, preset_rsvd);
			os_sleep_ms(48);
		}

		if (zoom != 0) {
			uint16_t zoom_cur = 0;
			if (VISCA_get_zoom_value(iface, camera, &zoom_cur) == VISCA_SUCCESS) {
				if (zoom_cur != zoom_got) {
					debug("libvisca_thread::thread_loop got zoom=%d", (int)zoom_cur);
				}
				os_atomic_set_long(&zoom_got, (long)zoom_cur);
			}
		}

		if (os_atomic_load_long(&proto) >= 2 && os_gettime_ns() - head_ask_ns > 25000000ULL) {
			// a protocol-2 head driven by the older law: its angle reports (the new path needs them to calibrate)
			head_ask_ns = os_gettime_ns();
			// a head that stops answering is noticed (and the link made again) also while nothing moves
			if (v2_exchange(false)) {
				fail_ms = 0;
				link_answers();
				v2_send_status_if_due();
			} else {
				fail_ms += os_gettime_ns() - head_ask_ns < V2_REPLY_WAIT_MS * 500000ULL
						   ? 700
						   : V2_REPLY_WAIT_MS;
			}
			ptz_changed = true; // come round again soon for the next report
		} else if (fine_ok && os_atomic_load_long(&proto) < 2 && os_gettime_ns() - head_ask_ns > 250000000ULL) {
			head_ask_ns = os_gettime_ns();
			ask_head_state();
		}

		if (!ptz_changed)
			os_sleep_ms(50);
	}
}

void libvisca_thread::set_config(struct obs_data *data_)
{
	pthread_mutex_lock(&mutex);

	obs_data_addref(data_);
	// Compare with the old settings before letting go of them. The settings come as a new object on every
	// change of any tracking setting; reading the old one after releasing it read freed memory, which often
	// looked like a new address, so the camera link was dropped and made again (73 times in one minute in a
	// service log, each time asking the head again what it is, and twice falling back to the coarse steps).
	if (data) {
		const char *address_old = obs_data_get_string(data, "address");
		int port_old = (int)obs_data_get_int(data, "port");
		const char *address_new = obs_data_get_string(data_, "address");
		int port_new = (int)obs_data_get_int(data_, "port");
		if (strcmp(address_old, address_new) || port_old != port_new) {
			data_changed = true;
			config_gen++;
		}
		obs_data_release(data);
	} else {
		data_changed = true;
		config_gen++;
	}
	data = data_;

	pthread_mutex_unlock(&mutex);
}

float libvisca_thread::raw2zoomfactor(int zoom)
{
	// TODO: configurable
	return expf((float)zoom * (logf(20.0f) / 16384.f));
}

bool libvisca_thread::ptz_type_modified(obs_properties_t *pp, obs_data_t *settings)
{
	(void)settings;
	if (obs_properties_get(pp, "ptz.visca-over-tcp.address"))
		return false;

	obs_properties_add_text(pp, "ptz.visca-over-tcp.address", obs_module_text("IP address"), OBS_TEXT_DEFAULT);
	obs_properties_add_int(pp, "ptz.visca-over-tcp.port", obs_module_text("Port"), 1, 65535, 1);
	return true;
}
