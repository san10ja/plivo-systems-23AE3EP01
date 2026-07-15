/* SENDER — XOR-parity piggyback, no feedback path.
 *
 * Wire format to the relay (port 47001), one packet per source frame:
 *   u32 big-endian seq | u8 flags | 160B current payload | [160B parity]
 *   flags bit0: parity present, covers frames (seq-1, seq-2) as XOR
 *   flags bit1: parity covers only frame seq-1 (used at seq==1)
 *
 * Parity is skipped when seq % 16 == 0 to hold relay bytes at
 * avg ~315 B/frame = 1.97x of the 160 B raw stream (cap 2.0x).
 * Every byte the relay sees counts, so the budget is engineered, not hoped.
 *
 * Loss recovery is receiver-side: XOR(prev1, prev2) lets one parity fix
 * either missing neighbour, and consecutive parities chain-decode burst
 * losses. Retransmission is useless here: request+reply each re-cross the
 * hostile network (>= 1 RTT of jitter), while parity rides 20 ms behind.
 *
 * build: make    (harness kills us at run end; forever loop is fine)
 */
#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PAYLOAD 160
#define HDR 5
#define PARITY_SKIP 16 /* no parity every Nth packet: keeps overhead < 2x */

int main(void) {
    int in_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in in_addr = {0};
    in_addr.sin_family = AF_INET;
    in_addr.sin_port = htons(47010);
    in_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(in_fd, (struct sockaddr *)&in_addr, sizeof in_addr) < 0) {
        perror("bind 47010");
        return 1;
    }

    int out_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in relay = {0};
    relay.sin_family = AF_INET;
    relay.sin_port = htons(47001);
    relay.sin_addr.s_addr = inet_addr("127.0.0.1");

    unsigned char in_buf[2048];
    unsigned char pkt[HDR + 2 * PAYLOAD];
    unsigned char prev1[PAYLOAD], prev2[PAYLOAD]; /* payloads of seq-1, seq-2 */
    int have_prev = 0; /* how many previous frames buffered (0..2) */

    for (;;) {
        ssize_t n = recvfrom(in_fd, in_buf, sizeof in_buf, 0, NULL, NULL);
        if (n < 4 + PAYLOAD) continue;

        uint32_t seq_be;
        memcpy(&seq_be, in_buf, 4);
        uint32_t seq = ntohl(seq_be); /* host order for arithmetic below */
        const unsigned char *cur = in_buf + 4;

        memcpy(pkt, in_buf, 4); /* seq, big-endian passthrough */
        uint8_t flags = 0;
        size_t len = HDR + PAYLOAD;
        memcpy(pkt + HDR, cur, PAYLOAD);

        if (have_prev > 0 && (seq % PARITY_SKIP) != 0) {
            flags = 1;
            unsigned char *par = pkt + HDR + PAYLOAD;
            if (have_prev == 1) {         /* only one prior frame exists */
                flags |= 2;               /* parity == prev1 verbatim */
                memcpy(par, prev1, PAYLOAD);
            } else {
                for (int k = 0; k < PAYLOAD; k++)
                    par[k] = prev1[k] ^ prev2[k];
            }
            len += PAYLOAD;
        }
        pkt[4] = flags;

        sendto(out_fd, pkt, len, 0, (struct sockaddr *)&relay, sizeof relay);

        memcpy(prev2, prev1, PAYLOAD);
        memcpy(prev1, cur, PAYLOAD);
        if (have_prev < 2) have_prev++;
    }
    return 0;
}
