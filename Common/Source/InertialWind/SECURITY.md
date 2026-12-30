# InertialWind: security specification

Status: draft, not approved. No code yet. It follows the functional specification in README.md of this folder and is read together with it.
"Security" here means two things: the usual one (hostile or broken inputs, memory safety, privacy, files) and the safety of the pilot, because the wind feeds the final glide and the arrival altitude, so a wrong wind can mislead a decision. The second is treated first.

## What is protected

1. The decisions of the pilot, which depend on the wind (final glide, arrival altitude, the wind arrow).
2. The running application: it must not crash, hang or slow down because of this module.
3. The privacy of the pilot: position, motion and the orientation of the phone.
4. The files the module writes.

## Where hostile or broken data can come from

1. The phone's sensors: faulty, uncalibrated, or reporting in bursts.
2. The GPS: spoofed, jumping, or late.
3. A Bluetooth or serial instrument that supplies the airspeed: any device in range that the pilot has paired, or a broken one, can send any number.
4. The saved deviation file: damaged, copied from another phone, or written by someone else.
5. The settings file of the profile (the wind method value).

## Requirements

### Safety of the output

1. The module never makes the wind better than its inputs allow. Every published wind carries an uncertainty, and the uncertainty is conservative (functional criterion 6).
2. No silent replacement: when the module has no valid estimate it publishes nothing, and the wind in use stays as it was. It never publishes zero or a default.
3. A new estimate may change the wind in use only within a limit per update (for example 3 m/s per GPS update); a larger difference is applied in steps. A wrong jump must not move the final glide at once.
4. A wind above 50 m/s, or an airspeed outside 10 to 100 m/s, is rejected and counts as an inconsistency.
5. Consistency check: the estimated wind, the airspeed and the ground velocity must agree within the declared uncertainty. Repeated disagreement (for example 5 of the last 10 updates) resets the module to Initializing and says so on screen.
6. The method is off unless the pilot chooses it. Choosing another wind method, or manual wind, switches it off immediately and leaves its estimate out.
7. The state (Initializing, Valid, Held, Unavailable) is always visible where the wind is shown; a held estimate is shown as held.

### Inputs

8. Every sample is checked before use: finite, inside the ranges of the functional specification, with a timestamp later than the previous one. Samples that fail are dropped and counted; the counter is available for the tests and the diagnosis.
9. The airspeed from an instrument is a measurement with a gate: a value that is far from what the filter predicts (a statistical test, with a fixed bound) is ignored and counted. A device that sends only bad values never moves the wind.
10. The GPS speed jump rule of the functional specification applies; a GPS that reports the same position for a long time (frozen) is treated as invalid.
11. No input can make the work per call larger: the work for one sample is constant and no queue grows without limit. A burst of sensor samples is handled by dropping the oldest ones, with a fixed capacity.

### Calculation

12. Fixed-size data only: no dynamic memory in the sample path, no recursion, no loops whose length depends on the input.
13. The covariance matrix is kept symmetric and positive. If it stops being so, or any state becomes not finite, the module resets itself to Initializing. It never emits a not-finite number.
14. No exceptions leave the module, and none cross the boundary with Java.
15. No new library: the small fixed-size matrix code is written in the module.

### Threads

16. Sensor samples arrive on a Java thread through the native functions of InternalSensors.cpp, while the calculation runs in the calculation thread and the screen is drawn in another. The module keeps its state in one place, handed over through one bounded buffer; the sensor callback only puts a sample into the buffer and returns, takes no lock for longer than the copy, and never waits for the calculation.
17. The module takes locks only in the order already used by LK8000 (flight data, then communication); no lock is held while the filter runs.
18. The Linux test build runs the tests also under ThreadSanitizer, AddressSanitizer and UndefinedBehaviorSanitizer; all must be clean.

### Android

19. No new permission in the manifest. The accelerometer, gyroscope and compass need none. The module asks for a sampling period of 20 ms (50 Hz) and no faster, so the permission for high sampling rates is not needed.
20. The sensors are subscribed only while the new device is selected and the method is Inertial, and are released when the activity is paused; the battery is not used otherwise.
21. The new device entry exists only on Android.

### The saved deviation

22. Where: in the application's private folder on Android, and in the LK8000 home folder outside the profiles elsewhere; not in the shared configuration folder, which pilots copy between phones. The file is created for the owner only, written to a temporary name and renamed (the same rules as the token store of the Soar Studio link).
23. Format: a small text or binary record of at most 1 KB with a version number, a checksum, the device model and a profile identifier, the deviation terms and the time. Read with fixed-size fields and strict parsing, never with an unbounded read of a string.
24. On reading: wrong version, wrong checksum, wrong size, values not finite or outside plus or minus 30 degrees, or a different device model, means the file is ignored. A valid file is used only as a prior with an enlarged uncertainty, and it is dropped if the first 90 degrees of turn disagree with it by more than a fixed bound. A copy from another cockpit must not bias the wind for more than the first turn.
25. The file is read once at start and written once at the end of a flight; it is never written more often than once per flight.

### Privacy and logging

26. The module sends nothing anywhere. It has no network code.
27. Raw sensor samples, positions and the deviation are not written to the standard log. Diagnostic lines are at debug level only, without positions, and rate-limited so that the log cannot grow without limit.
28. The files of the module are not IGC files and are outside what the Soar Studio sync looks at, so they are never uploaded. If the sensor recording of the plan is added later, it is local, off by default, switched on by the pilot, and outside the sync unless a separate specification says otherwise.

## Acceptance criteria

Each becomes at least one test.

1. Output limits: with a hostile airspeed (always 0, always 300 m/s, alternating) the wind stays within 1 m/s of the truth and the counters of rejected samples grow.
2. Step limit: a forced jump of 20 m/s in the estimate reaches the wind in use in steps of at most the limit.
3. Self-reset: a state forced to NaN, and a covariance forced not positive, each bring the module to Initializing with no not-finite output.
4. The garbage run of the functional specification (criterion 10) also under the three sanitizers, and a fuzzing run of one million samples with no failure.
5. Bounds: a burst of 100,000 samples in one call keeps the memory and the work constant; the oldest samples are dropped.
6. Frozen GPS and a GPS jump: rejected as in the specification.
7. Threads: one thread feeds sensor samples at 200 Hz while another runs the update at 50 Hz and a third reads the output, for 60 s, under ThreadSanitizer: no race, no deadlock, and the sensor thread never waits more than 1 ms.
8. Deviation file: a good file is used; each of the damaged cases (version, checksum, size, not finite, out of range, other device model, a file of 10 MB, a file that is a link, a file that is not readable) is ignored without crash and without log output of its content; the written file has mode 0600 and is replaced atomically (a test that stops the write halfway leaves the old file intact).
9. A deviation file from another cockpit (values of 20 degrees different) bias the wind by no more than 1 m/s after the first full turn.
10. Manifest: a check that the new code adds no permission and the module has no network code (a search test over its files for the network headers).
11. Idle: with another wind method selected, no sensor is subscribed beyond today's (Java side check), and the module's calls return at once.
12. Log: running the whole scenario produces no log line with a position, a raw sample or a deviation value, and at most a fixed number of lines per minute.

## Open points

1. The limit per update (criterion 3 of the requirements) and the thresholds of the consistency check, to be fixed with the synthetic flights.
2. Whether the device model is enough to bind the deviation file, or a profile identifier is also needed.
3. Whether LK8000's Linux test build already offers the sanitizers or they must be added to the build.
