/* RECEIVER — forward-immediately + XOR chain-decode, no feedback path.
 *
 * In from relay (47002):  u32 BE seq | u8 flags | 160B cur | [160B parity]
 *   flags bit0: parity present = XOR of frames (seq-1, seq-2)
 *   flags bit1: parity covers only seq-1
 * Out to player (47020):  u32 BE seq | 160B payload  (harness format)
 *
 * The player counts a frame if it arrives ANY time before its deadline and
 * keeps first arrival only, so the right move is: forward every new frame
 * the instant we can produce it, deduplicate, and never hold anything back.
 * There is no jitter buffer here on purpose — buffering adds delay and the
 * player already judges timing; our job is availability, not pacing.
 *
 * Recovery: a ring buffer keeps recent payloads and parities. Each parity
 * P(j) = f(j-1) XOR f(j-2); whenever exactly one of the pair is missing it
 * is reconstructed and forwarded. The fixpoint loop re-scans until no
 * progress, so consecutive parities chain-decode burst losses, and a frame
 * that is merely LATE (delay spike) is also regenerated early from parity.
 * Duplicates from the relay are absorbed by the dedup tags.
 */
#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PAYLOAD 160
#define HDR 5
#define RING 4096            /* ~82 s of frames; deadlines pass long before */
#define WINDOW 256           /* recovery scan window behind newest seq */

static unsigned char frame_data[RING][PAYLOAD];
static int64_t frame_tag[RING];   /* seq stored in slot, -1 = empty */
static unsigned char par_data[RING][PAYLOAD];
static int64_t par_tag[RING];
static uint8_t par_flags[RING];

static int out_fd;
static struct sockaddr_in player;

static int have_frame(int64_t seq) {
    return seq >= 0 && frame_tag[seq & (RING - 1)] == seq;
}

/* store + forward a frame the first time we can produce it */
static void deliver(int64_t seq, const unsigned char *payload) {
    if (seq < 0 || have_frame(seq)) return;
    int i = seq & (RING - 1);
    frame_tag[i] = seq;
    memcpy(frame_data[i], payload, PAYLOAD);
    unsigned char out[4 + PAYLOAD];
    uint32_t be = htonl((uint32_t)seq);
    memcpy(out, &be, 4);
    memcpy(out + 4, payload, PAYLOAD);
    sendto(out_fd, out, sizeof out, 0, (struct sockaddr *)&player,
           sizeof player);
}

int main(void) {
    memset(frame_tag, -1, sizeof frame_tag);
    memset(par_tag, -1, sizeof par_tag);

    int in_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in in_addr = {0};
    in_addr.sin_family = AF_INET;
    in_addr.sin_port = htons(47002);
    in_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(in_fd, (struct sockaddr *)&in_addr, sizeof in_addr) < 0) {
        perror("bind 47002");
        return 1;
    }

    out_fd = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&player, 0, sizeof player);
    player.sin_family = AF_INET;
    player.sin_port = htons(47020);
    player.sin_addr.s_addr = inet_addr("127.0.0.1");

    unsigned char buf[2048];
    int64_t max_seq = -1;

    for (;;) {
        ssize_t n = recvfrom(in_fd, buf, sizeof buf, 0, NULL, NULL);
        if (n < HDR + PAYLOAD) continue;

        uint32_t be;
        memcpy(&be, buf, 4);
        int64_t seq = (int64_t)ntohl(be);
        uint8_t flags = buf[4];

        deliver(seq, buf + HDR);
        if (seq > max_seq) max_seq = seq;

        if ((flags & 1) && n >= HDR + 2 * PAYLOAD) {
            int i = seq & (RING - 1);
            par_tag[i] = seq;
            par_flags[i] = flags;
            memcpy(par_data[i], buf + HDR + PAYLOAD, PAYLOAD);
        }

        /* fixpoint: keep sweeping while parities yield new frames */
        int progress = 1;
        while (progress) {
            progress = 0;
            int64_t lo = max_seq - WINDOW;
            if (lo < 1) lo = 1;
            for (int64_t j = lo; j <= max_seq; j++) {
                int i = j & (RING - 1);
                if (par_tag[i] != j) continue;
                if (par_flags[i] & 2) { /* parity is frame j-1 verbatim */
                    if (!have_frame(j - 1)) {
                        deliver(j - 1, par_data[i]);
                        progress = 1;
                    }
                    continue;
                }
                int64_t a = j - 1, b = j - 2;
                int ha = have_frame(a), hb = have_frame(b);
                if (ha == hb) continue; /* both known or both missing */
                unsigned char rec[PAYLOAD];
                const unsigned char *known =
                    frame_data[(ha ? a : b) & (RING - 1)];
                for (int k = 0; k < PAYLOAD; k++)
                    rec[k] = par_data[i][k] ^ known[k];
                deliver(ha ? b : a, rec);
                progress = 1;
            }
        }
    }
    return 0;
}
