# RUNLOG — The Flaky Network

All runs via `python3 run.py --profile <p> --delay_ms <d> --duration <s>`.
Overhead is deterministic in our design (no feedback, fixed packet sizes), so it
repeats exactly across runs.

| # | build | profile | delay_ms | dur | miss % | overhead | result | what changed and why |
|---|-------|---------|----------|-----|--------|----------|--------|----------------------|
| 1 | baseline | A | 40 | 15s | 22.13% | 1.02x | INVALID | Naive forward-once. Jitter (10–40ms) alone blows a 40ms deadline for late arrivals, plus ~2% loss. Confirms the problem is both timing and loss. |
| 2 | baseline | A | 60 | 15s | 2.40% | 1.02x | INVALID | Generous delay isolates pure loss: 2.40% ≈ profile A's 2% loss + dup noise. No delay value can fix loss → redundancy is mandatory. |
| 3 | baseline | B | 100 | 15s | 5.73% | 1.02x | INVALID | Same story at B's 5% loss. Sets the bar the design must clear. |
| 4 | v1 XOR parity | A | 60 | 15s | 2.40% | 1.03x | INVALID | First version of XOR-parity piggyback. Score identical to baseline and overhead only +1 byte/pkt → parity was never attached. **Bug: read the big-endian seq without ntohl(); the skip test `seq % 16` ran on byte-swapped values, which are divisible by 16 for all small seqs, so every packet "skipped" parity.** The assignment's network-byte-order hint, earned the hard way. |
| 5 | v2 (ntohl fix) | A | 60 | 15s | 0.53% | 1.97x | VALID | Parity now flows; overhead lands exactly at the engineered 1.97x. Misses drop 2.40% → 0.53%. |
| 6 | v2 | A | 50 | 15s | 1.60% | 1.97x | INVALID | Probing the floor. Recovery of a lost frame i arrives with packet i+1 at (i+1)*20ms + jitter; at delay 50 that budget (jitter ≤ 30ms) fails too often. |
| 7 | v2 | A | 55 | 30s | 0.87% | 1.97x | VALID | A's floor is ~55ms but margin is thin; 60 is the safe A number. |
| 8 | v2 | B | 100 | 30s | 1.00% | 1.97x | VALID (edge) | Analyzed playout_log.json: misses are NOT parity-skip slots (only 3/15) — they are the OLDER frame of double packet losses: chain-decode recovers f(i) at packet i+2, but f(i−1)'s deadline is 20ms earlier and d ≤ 20ms never happens (relay min delay is 20). Structural, not luck. |
| 9 | v2 | B | 110 | 30s | 0.27% | 1.97x | VALID | +10ms gives chain recoveries (depth-2: skip slots and double losses) the extra frame of headroom the analysis in #8 predicted. Comfortable margin for unseen profiles. **Grade at 110.** |

## Reading of the numbers
- Loss family of remedies: retransmission costs a feedback trip + resend, each
  re-crossing the hostile network (≥ 40–160ms on B) — dead on arrival at these
  delays. Redundancy-ahead-of-time costs only bytes, and the 2.0x cap buys
  exactly one extra payload per packet (with a small skip to stay under).
- XOR(prev1, prev2) beats a verbatim copy of prev1 at the same byte cost:
  it recovers *either* missing neighbour, and consecutive parities chain-decode
  burst losses (relay.py supports Gilbert-Elliott bursts and delay spikes on
  unseen profiles; a plain copy dies on any 2-burst).
- Overhead is fixed by construction: 165 + 160·(15/16) ≈ 315 B/frame = 1.97x,
  independent of network behaviour (relay counts bytes at receipt; duplicates
  are counted once).
