# NOTES

The sender piggybacks, on every media packet, a 160-byte XOR parity of the two
previous frames (`u32 seq | u8 flags | cur | XOR(prev1, prev2)`), skipping
parity on every 16th packet to pin relay bytes at 1.97x of the raw stream.
The receiver forwards every frame the instant it exists (the player keeps first
arrival, so holding anything back only adds risk), dedups via a seq-tagged ring
buffer, and runs a fixpoint decoder: any parity with exactly one missing
neighbour reconstructs it, so consecutive parities chain-decode burst losses
and even regenerate frames that are merely late from a delay spike.
No feedback path is used: a retransmission must cross the hostile network
twice before it can help, while parity rides 20ms behind the loss.
Single losses recover in one frame time; the binding constraint is the older
frame of a double loss, which decodes at depth 2 and needs delay ≥ 40ms + jitter.

**Grade at delay_ms = 110.** Measured: A@60 = 0.53%, A@55 = 0.87%,
B@100 = 1.00%, B@110 = 0.27% misses, all at 1.97x overhead (cap 2.0x).

It breaks when sustained one-way jitter exceeds ~90ms (direct and recovery
paths both blow the 110ms budget), when a loss burst runs longer than the
chain can decode before the oldest deadline (~L·20ms + jitter > 110ms, i.e.
bursts of 4+), or when losses cluster exactly on the 1-in-16 parity-skip slots.
