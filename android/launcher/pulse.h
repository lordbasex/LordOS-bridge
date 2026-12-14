/* pulse.h — Android's sound through a filtering PulseAudio proxy (docs/ANDROID.md §9.4).
 *
 * Android's audio HAL (Waydroid's, ALSA's pulse plugin over libpulse) speaks PulseAudio's native protocol. Handing it
 * the person's pipewire-pulse socket as Waydroid does would let anything in the container load modules, record any
 * source (including the monitor of what other apps play), move or mute other apps' streams and change the system
 * volume. Instead lord-droid listens on a socket of its own inside the container and relays each connection to the
 * person's pipewire-pulse, packet by packet, as the person:
 *   - commands are an allowlist: play, record (only while the microphone is allowed), the stream's own controls and
 *     latency queries; everything else gets PA_ERR_ACCESS without reaching the server;
 *   - a stream always uses the default device: a playback's sink and a recording's source (and its
 *     direct_on_input) are replaced, so a recording can't pick a monitor of other apps' sound;
 *   - a stream's properties are an allowlist (media.name, media.title, a plain media.role): no routing keys
 *     (target.object, node.*, stream.capture.sink, media.class, pipewire.*), no application.* / window.*;
 *   - the client's properties are replaced: one client "Android" (application.id org.lordos.android, the proxy's own
 *     pid), whatever Android says;
 *   - shared memory and memfd are switched off in the handshake, so every byte goes through the proxy and no fd
 *     crosses (fds sent over the socket are dropped);
 *   - packets are capped (PF_MAX_FRAME) and parsed with bounds checks: the client side is untrusted data.
 * The relay runs as the person in a mount namespace whose root holds only the person's pulse socket, and a network
 * namespace of its own, under seccomp (no open, no exec): it can reach pipewire-pulse and nothing else.
 * pulsefilter.c is pure logic (tests/pulse_test.c); pulseproxy.c is the relay loop. */
#ifndef LORD_DROID_PULSE_H
#define LORD_DROID_PULSE_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define PF_HDR        20u                   /* length, channel, offset hi, offset lo, flags; big endian */
#define PF_MAX_FRAME  (1u << 20)            /* a payload larger than this ends the connection */
#define PF_CONTROL    0xFFFFFFFFu           /* channel of command packets */
#define PF_MIN_PROTO  13u                   /* proplists everywhere; libpulse has sent ≥ 32 for years */

/* the PulseAudio commands the filter knows by name (pulsecore/native-common.h) */
enum {
    PA_C_ERROR = 0, PA_C_TIMEOUT = 1, PA_C_REPLY = 2,
    PA_C_CREATE_PLAYBACK_STREAM = 3, PA_C_DELETE_PLAYBACK_STREAM = 4,
    PA_C_CREATE_RECORD_STREAM = 5, PA_C_DELETE_RECORD_STREAM = 6,
    PA_C_AUTH = 8, PA_C_SET_CLIENT_NAME = 9, PA_C_LOOKUP_SINK = 10, PA_C_LOOKUP_SOURCE = 11,
    PA_C_DRAIN_PLAYBACK_STREAM = 12, PA_C_GET_PLAYBACK_LATENCY = 14, PA_C_GET_SERVER_INFO = 20,
    PA_C_GET_SINK_INFO = 21, PA_C_GET_SOURCE_INFO = 23,
    PA_C_SET_PLAYBACK_STREAM_NAME = 46, PA_C_SET_RECORD_STREAM_NAME = 47,
    PA_C_CORK_PLAYBACK_STREAM = 41, PA_C_FLUSH_PLAYBACK_STREAM = 42, PA_C_TRIGGER_PLAYBACK_STREAM = 43,
    PA_C_GET_RECORD_LATENCY = 57, PA_C_CORK_RECORD_STREAM = 58, PA_C_FLUSH_RECORD_STREAM = 59,
    PA_C_PREBUF_PLAYBACK_STREAM = 60,
    PA_C_SET_PLAYBACK_STREAM_BUFFER_ATTR = 72, PA_C_SET_RECORD_STREAM_BUFFER_ATTR = 73,
    PA_C_UPDATE_PLAYBACK_STREAM_SAMPLE_RATE = 74, PA_C_UPDATE_RECORD_STREAM_SAMPLE_RATE = 75,
    PA_C_ENABLE_SRBCHANNEL = 101, PA_C_REGISTER_MEMFD_SHMID = 103,
};
#define PA_E_ACCESS   1u
#define PA_E_PROTOCOL 7u
#define PA_PROTO_SHM   0x80000000u
#define PA_PROTO_MEMFD 0x40000000u

typedef struct { uint8_t *p; size_t n, cap; } PfBuf;
int  pf_put(PfBuf *b, const void *p, size_t n);     /* 0, or -1 past PF_BUF_MAX */
void pf_free(PfBuf *b);
#define PF_BUF_MAX (4u * PF_MAX_FRAME)

typedef struct {
    uint32_t version;       /* the protocol version the client asked for (flags removed); 0 before AUTH */
    uint32_t auth_tag;      /* the AUTH command's tag, until its reply is seen */
    int auth_pending;
    int recorded;           /* a record stream was let through on this connection */
    unsigned denied;        /* commands answered with PA_ERR_ACCESS */
    uint32_t last_denied;   /* the last command refused (for the proxy's log) */
    pid_t proxy_pid;        /* application.process.id in the client's properties */
} PfConn;

/* Mic policy for pf_client_packet */
#define PF_MIC_OFF 0
#define PF_MIC_ON  1

/* One complete packet (header + payload, n bytes) from the container's client. What may go on is appended to
 * to_server (as is or rewritten); an answer of the proxy's own (a refusal) to to_client. Returns 0, or -1 when the
 * connection must end (malformed, oversize, shared memory asked for). */
int pf_client_packet(PfConn *st, const uint8_t *pkt, size_t n, int mic, PfBuf *to_server, PfBuf *to_client);
/* One complete packet from the server: the AUTH reply's version loses its shm/memfd flags; the rest goes as is. */
int pf_server_packet(PfConn *st, const uint8_t *pkt, size_t n, PfBuf *to_client);
/* How many bytes the next packet in buf needs: 0 = it is complete (its size in *len), >0 = wait, -1 = bad. */
int pf_frame(const uint8_t *buf, size_t have, size_t *len);
/* The size of the tagstruct value at p (tag byte included), or -1 (tests use it too). */
long pf_value_size(const uint8_t *p, size_t n);

/* pulseproxy.c: as the person, relay connections accepted on listen_fd to server_path. mic_fd: an fd of a
 * root-owned file whose first byte is '1' while the microphone is allowed (re-read every second). Never returns
 * unless setup fails. */
int droid_pulse_proxy(int listen_fd, const char *server_path, int mic_fd);
int droid_pulse_seccomp(void);

#endif
