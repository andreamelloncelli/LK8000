# InertialWind: security specification

Status: draft, version 3, after the independent security review; aligned with version 3 of the functional specification (README.md in this folder), which it follows and is read with. Not approved. No code yet.
"Security" here means two things: the usual one (hostile or broken inputs, memory safety, privacy, files) and the safety of the pilot, because the wind feeds the final glide and the arrival altitude, so a wrong wind can mislead a decision. The second is treated first.

## What is protected

1. The decisions of the pilot, which depend on the wind (final glide, arrival altitude, the wind arrow).
2. The running application: it must not crash, hang, deadlock or slow down because of this module.
3. The privacy of the pilot: position, motion and the orientation of the phone.

## Where hostile or broken data can come from

1. The phone's sensors: faulty, stuck, uncalibrated, or reporting in bursts.
2. The GPS: spoofed, jumping, frozen or late.
3. A Bluetooth or serial instrument that supplies the airspeed: any device the pilot has paired, or a broken one, can send any number, and LK8000 checks nothing on it (it accepts any value above 1 m/s).
4. The settings file of the profile (the wind method value), which is read with no range check today.
5. The user: the wind method and the device can be changed in flight, while the calculation runs.
6. An instrument that supplies both the GPS and the airspeed can lie consistently; no check in the module can see it (residual risk, a decision of the owner).

## Requirements

### Safety of the output

1. The module never makes the wind better than its inputs allow. Every published wind carries an uncertainty, and the uncertainty is conservative (functional criterion 7).
2. No silent replacement: with no valid estimate the module publishes nothing and the wind in use stays as it was. It never publishes zero or a default.
3. Confirmation instead of a step limit. An estimate that differs from the wind in use by more than 3 m/s is published only after three consecutive estimates agree with it; nothing is published meanwhile. Nothing is published in the cycle in which the consistency check fails. The store cannot withdraw a measurement, and a measurement 60 s old still weighs about 88% of a new one, so a wrong estimate published just before leaving a thermal would keep its weight for the whole glide: the confirmation rule is the protection, because a correction afterwards is not possible. (If the owner accepts a function in the store that removes the module's recent measurements, it is called on every self-reset as well.)
4. Range of the output: finite components and a speed in [0, 30) m/s immediately before the call to the store. The store takes any measurement into its average; it only refuses to copy an average of 30 m/s or more to the wind in use. The module's check is the only gate.
5. Entry point and quality. The module publishes through the store's slot_newEstimate with the calculation loop's local copies, under the flight-data lock, and never through SetWindEstimate (its default quality is 6, and it writes the global data that the calculation thread overwrites at the end of the cycle). Quality is an integer from 1 to 5 derived from the uncertainty; never 6 (the manual override), never 0, negative or above 5 (a negative value becomes a huge weight because the store computes it in an unsigned integer).
6. Consistency check: the innovation of the filter, normalised by its own covariance, must stay under a fixed bound; the counters are per cause. Repeated failure (5 of the last 10 updates) resets the module to Initializing; nothing is published in that cycle. A message tells the pilot, at most once per cause every 5 minutes, so a reset loop cannot flood the cockpit.
7. Switching off. Choosing another wind method, or the manual method, in the configuration or in the wind dialog in flight, switches the module off. The user-interface path clears an atomic flag and releases the sensors at once; no estimate is published after the flag is cleared; the module's state is owned by the calculation thread and dropped by it within one calculation cycle. Entering a manual wind value alone does not switch the module off (the functional specification: the next estimate replaces it).
8. The method is read again, under the flight-data lock, in the same critical section as the store write. The wind dialog is changed to set the method before it writes the manual wind, so that an estimate published between the two cannot replace the wind the pilot has just entered.
9. The wind method read from a profile is range checked at load (0 to 5, otherwise circling).
10. The state is shown as the functional specification says: through the uncertainty infobox and one message. A held estimate keeps the quality of the last estimate in the store; this is a known limit and an open question for the owner (does the Held state have to change how the wind itself is shown).

### Inputs

11. Every sample is checked before use: finite and inside the ranges of the functional specification. A rejected sample is dropped and counted; it never counts against the filter and never resets the module. Order is checked per sensor stream: the three sensors are delivered interleaved and not ordered between them.
12. Clocks. The sensor timestamp may have another origin than the program's monotonic clock (on many phones it counts time in suspend). At each callback the module measures the offset between the two (arrival time minus event time, the minimum over a window); an offset that drifts or jumps is a fault, handled as a gap. GPS and airspeed samples are dated with the time of the calculation cycle that first sees them: the jitter of the cycle is inside the latency bound. The store dates every measurement with the time carried in the GPS data and weights by its absolute difference: a false time in the data is therefore not stopped at the store (stated residual risk), and the module counts its 5 s publishing interval on the monotonic clock. All time differences are computed in integers (nanoseconds since boot do not fit a float); a time step below a minimum (for example 1 ms) is rejected, so that a timestamp 1 ns later cannot make a rate huge.
13. The airspeed from an instrument is distrusted, not only gated. A value far from what the filter predicts is dropped and counted (statistical test with a fixed bound). In a turn the instrument's airspeed must agree with the airspeed that the turn itself gives, within a fixed bound; otherwise the instrument is distrusted for a fixed time (60 s, no flapping) and the module continues as phone alone with the phone-alone turn minimum. An airspeed not refreshed for 3 s is absent: the program keeps the last value of the airspeed for ever, only the barometric altitude expires. Plausible but wrong values (a constant offset, IAS sent as TAS, a unit error, a slow ramp, a frozen value) are the dangerous cases.
14. A GPS that repeats the same fix, or gives no new fix for T seconds while the speed is above a threshold (T and the threshold fixed with the flights), is treated as invalid; the module's input is the velocity, and a glider on the ground has the same position for a long time. A speed jump above 40 m/s in one second is rejected.
15. A GPS measurement is used once per new fix. The calculation loop also runs for the vario, the map and some drivers, with the same fix: feeding it twice would shrink the covariance and make the declared uncertainty too optimistic. The call sits after the check that stops the calculations when the GPS time has not advanced. With no GPS data the loop does not run at all: nothing that must happen at once or always depends on the loop.
16. Samples are never dropped silently. The buffer holds a fixed number of seconds of samples (10 s), and the work of one calculation cycle on the backlog has a fixed maximum (the capacity times the cost per sample, checked); beyond it the module drops samples and declares a gap, counted. (Implemented: the single-producer queue drops the newest sample when it is full, because only the consumer may remove the oldest; the consumer sees the counter rise and declares the gap, which has the same effect on the heading.) The heading is the integral of the gyroscope: a missing sample is missing rotation, so a gap raises the uncertainty and the heading is not trusted until the GPS (and, if level, the compass) bring it back. The same rule applies to a stall of the calculation loop (airspace warnings and the final glide run in it).

### Calculation

17. Fixed-size data only: no dynamic memory in the sample path, no recursion, no loops whose length depends on the input.
18. Hard bounds on every state (airspeed, wind below 30 m/s, latency, gyroscope bias, scale error, deviation terms); an upper cap on the covariance diagonal, above which the module resets; a floor on the published uncertainty (never below 0.3 m/s): a collapsed covariance is what misleads the pilot, and a state of 1e300 is finite. The covariance is kept symmetric and positive; if it is not, or a state is not finite, the module resets itself to Initializing and never emits a not-finite number.
19. No exception leaves the module and none crosses the boundary with Java: the entry points are noexcept (checked by static_assert) and the native functions catch everything.
20. No new library, in C++ or in Java or Gradle: the small fixed-size matrix code is written in the module. Every new file carries the GPL header of LK8000, and the module states the origin of its filter (own work, or the licence of any code it follows).

### Threads

21. Today the sensor callbacks run on the Android main thread (the C++ interface runs on its own thread) and setAcceleration takes the communication lock for every sample, a lock that other threads hold while a device is opened and while every NMEA sentence is parsed: its wait is unbounded, at about 100 callbacks a second. The three new native callbacks therefore take neither the communication lock nor the flight-data lock. They push into a fixed-size single-producer, single-consumer buffer owned by the module, with static lifetime (not owned by the port or the device descriptor, which are destroyed when the device changes), and read an atomic flag that says whether the module is active. The existing acceleration path, which takes the lock, is left as it is and the raw accelerometer sample for the module is split from it.
22. Lock order. In the code the communication lock is taken first and then the flight-data lock (the barometer callback; every NMEA sentence). The module never holds both; it takes the flight-data lock only to publish, as Turning.cpp does for the altitude, and never while the filter runs. Code that took them in the other order would deadlock against the existing paths.
23. The filter runs in the calculation loop, on the samples stored in the buffer.
24. Sanitizers and the test program: see Testing below.

### Android

25. No new permission in the manifest. The accelerometer, gyroscope and compass need none. The module asks for a sampling period of 20 ms (50 Hz), a hint that Android may not follow; the code today asks for the fastest rate with no parameter, so the rate becomes a parameter per sensor (the pressure sensor keeps its own) and the field identifier used by the callbacks is cached. Without the permission for high rates Android limits sensors to 200 Hz (Android documentation); the load on the main thread is bounded by the lock-free callbacks, not by the request.
26. The sensors are subscribed if and only if the method is Inertial and a port has the device "Internal Inertial", and are released when the method or the device changes and when the application stops. Whether they are also released when the activity is paused in flight (a call, another application) is a decision of the owner: today only the view pauses and the pressure sensor keeps running.
27. The device entry is in the one table of devices for all platforms; on a phone without the sensors, or on another platform, it reports Unavailable and subscribes nothing. Two ports both set to "Internal Inertial": the first is used, the second reports Unavailable. In the simulator and in replay the module is idle.
28. Subscribing the accelerometer must not change what is visible: the raw samples go to the module only, not to the load factor and the acceleration drawing; a test checks it.

### Privacy and logging

29. The module sends nothing anywhere and has no network code. Once the wind is in the flight data, it leaves through the existing paths (the flight recorder, live tracking, instruments): this requirement covers the module, not its output.
30. The log uses a closed list of messages made of counters and state names only, with no floating-point fields (a test cannot recognise "a position" in a line, but it can check the source for the list). Diagnostic values (airspeed, heading, latency, compass terms) go only to the diagnosis structure read by the tests and, if the owner wants it, by a debug screen; they are never logged. Messages are written only in debug builds and are rate-limited.
31. The module writes no file in the first version. Any file added later is not an IGC file and stays outside what the Soar Studio sync looks at, so it is never uploaded. If the sensor recording of the plan is added, it is local, off by default, switched on by the pilot, and outside the sync unless a separate specification says otherwise.

## Testing

1. The core and its buffer are built as a separate test program that knows nothing of Android or LK8000 (there is a precedent for a standalone build in the repository), built three times: with the address and undefined-behaviour sanitizers, with the thread sanitizer (the two cannot be in one binary), and plain. A continuous-integration job runs it and fails the pull request. Today there is no sanitizer support anywhere, the unit tests are compiled into the application in debug and test builds and run at every start (also on the phone), and no job runs them.
2. The long tests (stress, many seeds, the million-sample run, the endurance run) are outside the tests that run at start-up.
3. The core includes only named standard headers and its own (an allow-list, checked by a test); this enforces "knows nothing of Android or LK8000" and the rule on libraries.
4. "Fuzzing" means a coverage-guided fuzzer over the sample interface for a fixed time, not only random data.

## Acceptance criteria

Each becomes at least one test that can fail. Where a limit is given as "within X of the truth", the flight, the time of measurement, the percentile and the number of runs are those of the functional specification (the standard flight S1, 50 seeds, the 90th percentile) unless stated.

1. Hostile airspeed, gross: always 0, always 300 m/s, alternating, NaN: the wind stays within 1 m/s of the truth, the module is never reset by it, and the counters of rejected samples grow.
2. Plausible wrong airspeed: a constant offset of 5 m/s, IAS sent as TAS at 2000 m, knots read as m/s, a ramp of 0.1 m/s per second, a value frozen after the instrument disconnects (and not refreshed for more than 3 s): the instrument is distrusted within 60 s and the wind error stays within the phone-alone limits, or the declared uncertainty covers it.
3. Poisoned estimate: one estimate wrong by 10 m/s injected at quality 5, then correct ones, also when the turn ends right after the wrong one: the wind LK8000 shows stays within 1 m/s.
4. Confirmation: an estimate that differs by more than 3 m/s from the wind in use is not published until three consecutive estimates agree; nothing is published in the cycle of a failed consistency check.
5. Self-reset: a state forced to NaN, a state forced outside its bound, a covariance forced not positive, and a covariance above the cap each bring the module to Initializing with no not-finite output; the published uncertainty is never below the floor. A wind step of 8 m/s in the truth, and a heading error of 40 degrees injected, reset the module within a fixed number of updates, with nothing published meanwhile.
6. Quality and range: the quality written to the store is always an integer from 1 to 5, never 6; nothing at or above 30 m/s is passed to the store; the default-argument path of SetWindEstimate is not used (a test over the call sites).
7. Race on the method: one thread publishes while another changes the method to manual and writes a manual wind, with the dialog's new order: the manual wind is never replaced after the method is manual; no estimate is published after the flag is cleared; the state is dropped within one calculation cycle (two threads, under the thread sanitizer).
8. Settings: a wind method of -1, 6, 99 and text read from a profile gives circling.
9. Gaps: a stall of the calculation loop for 5 s with the sensors running is a gap: the number dropped is the number sent minus the capacity, there are no allocations (a counting allocator), the time of the next update is below the fixed bound, and the state is not Valid until the heading is recovered.
10. Stuck sensors: a gyroscope or accelerometer stuck at zero or at a constant while the GPS turns never gives a Valid estimate.
11. Clocks: offsets between the sensor clock and the program's clock of 0, 1 hour and a jump: handled as specified; the order is checked per stream; a timestamp 1 ns later is rejected.
12. GPS: a frozen fix, a repeated fix, a jump above 40 m/s, and the same fix fed twice by the loop: the uncertainty after the second feed is not smaller than after the first.
13. Garbage and fuzzing: the garbage run of the functional specification and a coverage-guided fuzzing run of a fixed time over the sample interface, under the address, undefined-behaviour and thread sanitizers, with no failure.
14. Threads: one thread feeds sensor samples at 200 Hz, a second runs the update at 50 Hz, a third reads the output, for 60 s, under the thread sanitizer: no race, no deadlock, and the callback never takes a lock and never blocks (the time of the callback is below a fixed bound).
15. Switches: the sensors are subscribed if and only if the method is Inertial and a port has "Internal Inertial"; this holds in each of the six combinations of the functional specification, with two ports both set to the device, in the simulator and in replay, with the device changed in flight while the calculation is inside the update (no use after free), and when the method is changed in flight (an instrumented test or the logged list of subscriptions).
16. Manifest and libraries: the new code adds no permission and no dependency; the core's includes are on the allow-list.
17. Log: the source of the module contains only messages from the closed list; running the whole scenario produces at most a fixed number of lines per minute.
18. Resource budget: at most 5% of one core on the reference phone and at most a stated extra current, measured and written in the pull request; an endurance run of 8 simulated hours with no growth of memory, counters or log and no loss of time precision.

## If saving the compass deviation is added later

The functional specification leaves it out of the first version. If it is added, these rules apply and each becomes tests.
1. Where: in the application's private folder on Android, and in the LK8000 home folder outside the profiles elsewhere; not in the shared configuration folder, which pilots copy between phones. The file is created for the owner only (mode 0600), written to a temporary name and renamed, opened without following links. It is excluded from Android backup and from device transfer (the transfer includes the whole private folder: the data extraction rules are extended, and the repository's backup check, which matches only the names of the sync files, is extended too). The token store is the model for the mode and the rename only: it reads the whole file before checking its size.
2. Format: a record of at most 1 KB with a version number, a checksum, the device model and a profile identifier, the deviation terms and the time, read with fixed-size fields and strict parsing, never with an unbounded read of a string.
3. On reading: wrong version, checksum or size, values not finite or outside plus or minus 30 degrees, or a different device model, means the file is ignored. A valid file is used only as a prior with an enlarged uncertainty and is dropped if the first 90 degrees of turn disagree with it by more than a fixed bound. A copy from another cockpit must not bias the wind for more than the first turn.
4. Read once at start, written once at the end of a flight.
5. Tests: each damaged case (version, checksum, size, not finite, out of range, other device model, a file of 10 MB, a link, not readable) is ignored without crash and without log output of its content; the written file has mode 0600 and is replaced atomically (a write stopped halfway leaves the old file intact); a file from another cockpit biases the wind by no more than 1 m/s after the first full turn.

## Open points

1. The thresholds of the consistency check, the statistical gate, the agreement bound for the instrument airspeed, the frozen-GPS time, the minimum time step and the callback time bound, to be fixed with the synthetic flights.
2. The airspeed range of 10 to 100 m/s holds for gliders; other aircraft categories (a decision of the owner) need their own range.
3. The decisions of the owner listed in README.md: wind of 30 m/s or more, manual wind, the stale wind in the glide, the pause of the application, a change to the wind store, the hostile instrument as residual risk, the test program and CI job.
