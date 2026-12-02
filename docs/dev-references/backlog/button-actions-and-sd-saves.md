---
title: Button Actions and SD Saves Backlog
description: Audit redundant button callbacks, display redraws, and SD saves across Leaf.
---

# Button Actions and SD Saves Backlog

**Status** — Open. Start the audit after the stable `v0.2.5` release.

## Waypoint selection timing

During `v0.2.5` bench testing, the operator confirmed the same two future route points on
Navigate on Leaf 3.2.6 and 3.2.8. The 3.2.6 capture retained a 125 ms slot with a Center event
and a Navigate redraw, followed by 11 skipped scheduler ticks at the next dispatch. The
3.2.8 recorded a 114 ms peak during button activity, with no retained trace identifying the
specific press. The captures measured elapsed task time, including waits.

On release, the button driver dispatches both `CLICKED` and `RELEASED` in the same poll.
Navigate redraws on both. Confirming a future route point calls `activateRoute()`, which
saves `/routes/active.json` during `sequenceWaypoint()` and again after updating navigation.
Both saves synchronously write, flush, verify, and promote the file on SD. The capture groups
these operations together. Time each stage to find how much it contributed.

## Audit scope

- Trace press, click, release, hold, and repeat through the dispatcher and its subscribers
  on every page and modal. Find duplicate redraws, repeated work invoked directly and through
  callbacks, and work triggered by events that leave visible state unchanged. Preserve
  immediate feedback, held scrolling, sound cues, and deliberate repeat behavior.
- Trace route and waypoint selection, progression, restart, cancellation, import, and
  restoration across the device UI and Web App. Consolidate duplicate writes of the same
  state within one logical action and save the final state for that action. Check other
  persistent actions, including settings, profiles, flight stop, and Logbook operations,
  for equivalent duplicate SD saves. Preserve distinct state transitions and recovery retries.
- Keep the checked-write readback, failure handling, and SD ownership protections when
  consolidating saves. Verify the active point still restores after reboot and that a failed
  save leaves recoverable state.

## Verification

Repeat the two Navigate confirmations on 3.2.6 and 3.2.8. Time each save, navigation update,
and redraw with bounded RAM instrumentation. Compare calls per action, elapsed time, missed
ticks, and barometer, IMU, audio, and IGC continuity before and after the changes. Exercise
clicks, holds, and repeats in the simulator and verify recovery on hardware with normal,
slow, and unavailable SD media.

[Vario timing robustness](https://leafvario.com/dev-references/backlog/vario-timing-robustness/)
· [SD card write robustness](https://leafvario.com/dev-references/backlog/sd-card-write-robustness/)
