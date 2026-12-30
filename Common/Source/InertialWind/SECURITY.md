# InertialWind: security specification

Status: draft, version 2, aligned with version 2 of the functional specification (README.md in this folder), which it follows and is read with. Not approved. No code yet.
"Security" here means two things: the usual one (hostile or broken inputs, memory safety, privacy, files) and the safety of the pilot, because the wind feeds the final glide and the arrival altitude, so a wrong wind can mislead a decision. The second is treated first.

## What is protected

1. The decisions of the pilot, which depend on the wind (final glide, arrival altitude, the wind arrow).
2. The running application: it must not crash, hang or slow down because of this module.
3. The privacy of the pilot: position, motion and the orientation of the phone.

## Where hostile or broken data can come from

1. The phone's sensors: faulty, uncalibrated, or reporting in bursts.
2. The GPS: spoofed, jumping, frozen or late.
3. A Bluetooth or serial instrument that supplies the airspeed: any device in range that the pilot has paired, or a broken one, can send any number.
4. The settings file of the profile (the wind method value).
5. The user: the wind method and the device can be changed in flight.

## Requirements

### Safety of the output

1. The module never makes the wind better than its inputs allow. Every published wind carries an uncertainty, and the uncertainty is conservative (functional criterion 7).
2. No silent replacement: when the module has no valid estimate it publishes nothing, and the wind in use stays as it was. It never publishes zero or a default.
3. A new estimate may change the published wind only within a limit per update (provisionally 3 m/s); a larger difference is applied in steps. A wrong jump must not move the final glide at once.
4. A wind of 30 m/s or more (the limit of the wind store, which ignores it silently), or an airspeed outside 10 to 100 m/s, is rejected and counts as an inconsistency.
5. The quality given to the wind store follows the uncertainty (functional specification, Outputs) and is never 6, the value the store takes as a manual override that erases the older measurements. Nothing is published below the publishing limit.
6. Consistency check: the estimated wind, the airspeed and the ground velocity must agree within the declared uncertainty. Repeated disagreement (for example 5 of the last 10 updates) resets the module to Initializing and says so on screen.
7. The method is off unless the pilot chooses it. Choosing another wind method, or manual wind, in the configuration or in the wind dialog during flight, switches it off at once: the sensors are released, the state is dropped, the wind in use and the store are untouched.
8. The state (Initializing, Valid, Held, Unavailable) is always visible where the wind is shown; a held estimate is shown as held.

### Inputs

9. Every sample is checked before use: finite, inside the ranges of the functional specification, with a timestamp later than the previous one. Samples that fail are dropped and counted; the counter is available for the tests and the diagnosis.
10. The airspeed from an instrument is a measurement with a gate: a value far from what the filter predicts (a statistical test, with a fixed bound) is ignored and counted. A device that sends only bad values never moves the wind.
11. The GPS speed jump rule of the functional specification applies; a GPS that reports the same position for a long time (frozen) is treated as invalid. The time of a GPS or instrument sample is its arrival time on the monotonic clock, never a time carried in the data, which a faulty or hostile source could set. The latency is estimated within 0 to 1.5 s; a latency outside this range is an inconsistency.
12. No input can make the work per call larger: the work for one sample is constant and no queue grows without limit. A burst of sensor samples is handled by dropping the oldest ones, with a fixed capacity.

### Calculation

13. Fixed-size data only: no dynamic memory in the sample path, no recursion, no loops whose length depends on the input.
14. The covariance matrix is kept symmetric and positive. If it stops being so, or any state becomes not finite, the module resets itself to Initializing. It never emits a not-finite number.
15. No exceptions leave the module, and none cross the boundary with Java.
16. No new library: the small fixed-size matrix code is written in the module.

### Threads

17. Today the sensor samples arrive on the main (user interface) thread through the native functions of InternalSensors.cpp, which take the communication lock for every sample; the calculation runs in the calculation loop, once per GPS update, on another thread, and the screen is drawn in a third. The module keeps its state in one place, handed over through one bounded buffer: the sensor callback only copies the sample into the buffer and returns, takes no lock for longer than the copy, and never waits for the calculation; the filter processes the stored samples in the calculation loop. A rate of 50 Hz keeps the load on the main thread small; a faster rate is not requested.
18. The module takes locks only in the order already used by LK8000 (flight data, then communication); no lock is held while the filter runs.
19. The Linux test build runs the tests also under ThreadSanitizer, AddressSanitizer and UndefinedBehaviorSanitizer; all must be clean.

### Android

20. No new permission in the manifest. The accelerometer, gyroscope and compass need none. The module asks for a sampling period of 20 ms (50 Hz) and no faster, so the permission for high sampling rates is not needed. The code today asks for the fastest rate and has no rate parameter: the parameter is added.
21. The sensors are subscribed only while the device is "Internal Inertial" and the method is Inertial, and are released when the activity is paused, when the method or the device changes, and when the application stops; the battery is not used otherwise.
22. The device entry is in the one table of devices for all platforms; on a phone without the sensors, or on another platform, it reports Unavailable and subscribes nothing.
23. Subscribing the accelerometer must not change what is visible: the raw samples go to the module only, not to the load factor and the acceleration drawing (functional specification, touches 9); a test checks it.

### Privacy and logging

24. The module sends nothing anywhere. It has no network code.
25. Raw sensor samples, positions and any module state are not written to the standard log. Diagnostic lines are at debug level only, without positions, and rate-limited so that the log cannot grow without limit.
26. The module writes no file in the first version (the functional specification leaves saving the compass deviation out). Any file added later is not an IGC file and stays outside what the Soar Studio sync looks at, so it is never uploaded. If the sensor recording of the plan is added, it is local, off by default, switched on by the pilot, and outside the sync unless a separate specification says otherwise.

## Acceptance criteria

Each becomes at least one test.

1. Output limits: with a hostile airspeed (always 0, always 300 m/s, alternating) the wind stays within 1 m/s of the truth and the counters of rejected samples grow.
2. Step limit: a forced jump of 20 m/s in the estimate reaches the published wind in steps of at most the limit.
3. Self-reset: a state forced to NaN, and a covariance forced not positive, each bring the module to Initializing with no not-finite output.
4. The garbage run of the functional specification (criterion 17) also under the three sanitizers, and a fuzzing run of one million samples with no failure.
5. Bounds: a burst of 100,000 samples in one call keeps the memory and the work constant; the oldest samples are dropped.
6. Frozen GPS, a GPS jump, and a GPS whose data carry a false time: rejected or ignored as in the specification.
7. Threads: one thread feeds sensor samples at 200 Hz while another runs the update at 50 Hz and a third reads the output, for 60 s, under ThreadSanitizer: no race, no deadlock, and the sensor thread never waits more than 1 ms.
8. Quality and limits: the module never writes quality 6 and never passes 30 m/s or more to the store; nothing is published below the publishing limit.
9. Switches: in each of the six combinations of the functional specification the sensors are subscribed only in the fourth; changing the method or the device in flight releases them at once; otherwise no sensor is subscribed beyond today's (an instrumented test or the logged list of subscriptions); in every other combination the module's calls return at once.
10. Manifest and network: the new code adds no permission and the module has no network code (a search test over its files for the network headers).
11. Log: running the whole scenario produces no log line with a position, a raw sample or a state value, and at most a fixed number of lines per minute.

## If saving the compass deviation is added later

The functional specification leaves it out of the first version. If it is added, these rules apply and each becomes tests.
1. Where: in the application's private folder on Android, and in the LK8000 home folder outside the profiles elsewhere; not in the shared configuration folder, which pilots copy between phones. The file is created for the owner only (mode 0600), written to a temporary name and renamed, like the token store of the Soar Studio link.
2. Format: a record of at most 1 KB with a version number, a checksum, the device model and a profile identifier, the deviation terms and the time, read with fixed-size fields and strict parsing, never with an unbounded read of a string.
3. On reading: wrong version, checksum or size, values not finite or outside plus or minus 30 degrees, or a different device model, means the file is ignored. A valid file is used only as a prior with an enlarged uncertainty and is dropped if the first 90 degrees of turn disagree with it by more than a fixed bound. A copy from another cockpit must not bias the wind for more than the first turn.
4. Read once at start, written once at the end of a flight.
5. Tests: each damaged case (version, checksum, size, not finite, out of range, other device model, a file of 10 MB, a link, not readable) is ignored without crash and without log output of its content; the written file has mode 0600 and is replaced atomically (a write stopped halfway leaves the old file intact); a file from another cockpit biases the wind by no more than 1 m/s after the first full turn.

## Open points

1. The limit per update (requirement 3) and the thresholds of the consistency check, to be fixed with the synthetic flights.
2. The bound of the statistical gate for the airspeed and the GPS, to be fixed with the synthetic flights.
3. Whether LK8000's Linux test build already offers the sanitizers or they must be added to the build.
