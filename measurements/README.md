# Measurements

Captures kept because a conclusion rests on them. Raw `tui/nrflog-*.log`
output is gitignored; copy a log here only when it answers a question.

## margin-baseline-541.log

Module 8, exercise E2. Scan responder before the round watchdog existed.
541 valid exchanges (`C1 - C0 == 386` on every one).

Margin `C2 - C3`, in 62.5 ns ticks:

| ticks | n |
|---|---|
| 330 | 532 |
| 329 | 4 |
| 326 | 1 |
| 324 | 3 |
| 323 | 1 |

Mode 330 (20.625 us), worst case 323 (20.188 us).

The point of the run: at 37 samples the same firmware reported "330,
always, zero spread". The tail only appeared past N=500. The mean was
never the number that mattered.

## margin-optimised-366.log

Same firmware plus the round watchdog, after inlining
`timer_check_event_cmp` and moving three items off the critical path
(redundant watchdog re-read, `radio_disable_short`, and the write-buffer
stall in `nrf_event_clear`).

366 valid exchanges. Mode 324, worst case 322.

Net: the watchdog costs 6 ticks of typical margin and ~1 tick of worst
case, in exchange for hang-freedom in every phase. The spread also
collapsed from 7 ticks to 4 - the three items removed were not just slow,
they were the source of the tail.

## Derived quantities

Both logs print three numbers per exchange. With
`cost = C3 - C0 = 386 + (C2 - C1) - (C2 - C3)`:

- `C1 - C0` = 386 always. Validity check: any other value means the four
  captures came from different exchanges.
- `C2 - C1` = 4 or 6 ticks, never odd. The END-to-DISABLED turnaround,
  quantised at 125 ns. Long assumed to be 1-2 us; it is 250-375 ns.
- `C2 - C3` = the margin against the deadline.
