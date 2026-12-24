# Oar management release checks

Run these checks on a spare rig before publishing a sensor release. Do not
use a stick containing the only copy of a calibration recording. Keep USB
recovery images for both builds. Use a separate test key as described in
[Signing StickS3 updates](oar-signing.md); both ends must have the same pin.

1. **Baseline.** With a heart-rate strap, Shelly button and eight assigned
   sticks, record a fixed interval at 20 Hz. Include both sides of a seat,
   an old telemetry-only stick and a `sticks3_cal`. Note per-stick packets/s,
   maximum gaps, HR gaps, scanner resets and battery voltage change. Repeat
   the same motions and interval after upgrading. Compare the logs; don't
   infer actual reception rate from the configured rate.
2. **Approval.** Reject one comparison on the Tab5 and another on the stick.
   Confirm neither grants control. Approve the matching code on both devices,
   then verify all eight upgraded sticks after restarting the Tab5. Check
   that a different Tab5 cannot change a setting using only the seat ID.
   Move a stick to another seat, then unlink locally on the stick and verify
   the previous controller cannot change it. Relink using the new controller.
3. **Commands.** Switch one side through 20, 30 and 40 Hz and reboot it.
   Check its saved rate and the other side's unchanged rate. Check that the
   HR strap keeps reporting and the button works again after every command,
   timeout or cancellation. Verify power-off needs confirmation and targets
   just that stick. Test wake, charging and USB-powered behavior separately.
4. **Calibration.** Start with prepared, empty storage. Start, refresh, stop
   and refresh again. Verify the stick shows the same recorder state, power
   off is refused during capture, and a saved log cannot be overwritten.
   Export it with `tools/stick_cal.py` and inspect the 100 Hz timestamps.
   Confirm neither calibration nor legacy firmware is offered a wireless update.
5. **Cache.** Download a signed release, restart without Wi-Fi and check
   the cached version. Interrupt a newer download and verify the prior copy
   survives. On a spare SD card test a truncated file, modified payload and
   mismatched signature. None may be sent to a stick. Confirm updates cannot
   start during recording or with either battery below 25%.
6. **Install.** Select two eligible sticks. Cancel during transfer, then
   repeat with a radio dropout. Verify the original version still boots
   when interrupted before activation. Retry, confirm each stick's new
   version independently and check the saved rate, identity and approval.
   Verify equal and older releases cannot replace it. Confirm charge sleep
   does not interrupt a long update.
7. **Rollback.** On a spare standard stick only, use a test-signed build
   that deliberately fails the first-boot IMU check. Verify it returns to
   the previous version and the Tab5 never reports a verified upgrade.
   Repeat after a reset during the trial. Verify USB recovery separately.

Record build IDs, board revisions, transfer times, power source, per-device
outcomes and any radio regressions. A successful build is not a bench result.
