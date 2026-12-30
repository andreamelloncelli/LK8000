# InertialWind: wind from the phone's inertial sensors

Status: functional specification, version 3.1, approved by the owner on 2026-12-30 with the recommended answers to all the decisions (compass not required for the phone alone, no saving of the deviation, publishing limit 1.0 m/s, gliders only, a device entry kept, two standard deviations, the instrument's heading ignored, the 30 m/s limit rejects, a manual wind is replaced by the next estimate, pause releases the sensors, no change to the wind store, hostile GPS plus airspeed accepted as residual risk, a separate test program with a CI job).
Implementation, in steps with one commit each: (1) the calculation core and its standalone tests: done (Estimator, WindFilter, YawRate, SampleBuffer and the tests in test/, green plain and under the address, undefined-behaviour and thread sanitizers); (2) the Android sensors and the device entry; (3) the wind method value, the dialogs, the profile range check and the call in the calculation loop; (4) the uncertainty infobox; (5) the continuous-integration job. Not yet in the core: the distrust of a plausible but wrong instrument airspeed (SECURITY.md, 13), the state flags for the message limit, and the clock-offset fault for drift (only the jump is handled).
Branch: feature/inertial-wind, from develop. The security specification is SECURITY.md in this folder.
Numbers marked "prototype" were measured on 2026-12-30 with a three-dimensional prototype (Python, 40 seeds, 90th percentile of the error, ideal coordinated turns; it does not model sideslip, wind that changes with altitude or turbulence). Numbers marked "provisional" are choices not yet measured. Both are re-checked on the C++ synthetic flights.

## Purpose

Estimate the wind while the glider turns, using the gyroscope, accelerometer and compass of the phone with the GPS, and hand it to LK8000 like the other automatic wind methods. It must reach a useful estimate sooner than the circling method (which needs a full circle) and it must say how reliable the estimate is, honestly: the pilot uses the wind in the final glide.

## Scope

In:
1. A new wind calculation method, "Inertial": one more value of the existing automatic wind setting (today 0 manual, 1 circling, 2 zig-zag, 3 both, 4 external; the new one is 5).
2. A new entry in the device list, "Internal Inertial" (name to be confirmed), which makes the phone's inertial sensors available.
3. A calculation core that knows nothing of Android or LK8000: it receives numbers, returns a wind and its uncertainty.
4. A new infobox with the uncertainty of the wind.

Out: recording the sensors to a file; saving the compass deviation between flights (see Decisions); attitude from an instrument; changes to the circling and zig-zag methods; the Condor simulator as a test of the phone-alone version.

Aircraft: the first version is for gliders (airspeed 25 to 45 m/s, 360 degrees in about 25 s). Paragliders and hang gliders, who often have no airspeed instrument and would use the phone-alone version most, need their own slow standard flight and limits; whether they are in the first version is a decision for the owner.

## The two switches, and what happens in each combination

The wind method is set in the wind dialog (which can be changed in flight) and in the configuration. The device is set in the device settings.

1. Method not Inertial, device "Internal": nothing changes from today; the module is idle.
2. Method not Inertial, device "Internal Inertial": the device behaves as "Internal"; the inertial sensors are not subscribed; the module is idle.
3. Method Inertial, device "Internal": state Unavailable; one message tells the pilot to select "Internal Inertial"; the wind in use is unchanged.
4. Method Inertial, device "Internal Inertial": the sensors are subscribed (gyroscope, accelerometer, magnetic field), the module runs.
5. Instrument on another port (for example the S100 for GPS and airspeed) with "Internal Inertial" on a second port: the module takes the phone's sensors from the Internal Inertial device, the GPS that LK8000 already uses for the position, and the airspeed from any device that supplies it.
6. Method changed in flight: switched on, the sensors are subscribed and the state is Initializing; switched off, the sensors are released at once, the module's state is dropped, the wind in use and the wind store are untouched.

## What the pilot sees

1. Wind settings: a sixth choice, "Inertial". It switches off the circling and zig-zag calculations, as "external" does today.
2. Device settings: "Internal Inertial". On a phone without a gyroscope or a compass the entry exists but the module reports Unavailable (the device list is one table for all platforms).
3. Wind: the estimate reaches the wind store with a quality value derived from the uncertainty (see Outputs); what the pilot sees in the wind values and the arrow is the store's average, which includes older estimates (the store weights by quality, time and altitude, over up to one hour and 1000 m). The limits of the acceptance criteria are on the module's estimate and, separately, on the wind LK8000 shows (criterion 15).
4. Uncertainty infobox: two standard deviations of the wind vector, in the wind speed unit of the pilot, named so. Dashes when there is no estimate or another method is selected. The growing uncertainty of the Held state appears only here; the store keeps the quality of the last estimate.
5. When a sensor is missing the pilot is told once with a short message and the method does nothing.
6. A manual wind entry in Inertial mode behaves as with the circling method: it is the wind in use until the next published estimate replaces it (the owner may prefer to hold it for a while: see Decisions). The wind dialog today writes the manual wind (quality 6) before it changes the method, and does so on every OK, also when only the method changed: the order is reversed (method first), so that an estimate published between the two cannot replace the wind the pilot has just entered.

## Inputs, with units and time

1. Gyroscope: angular rate vector, rad/s, phone axes, requested at 50 Hz (a sampling period of 20 ms; today the code asks for the fastest rate and has no rate parameter, so one is added).
2. Accelerometer: specific force vector, m/s², phone axes, same rate.
3. Magnetic field: microtesla, phone axes, 5 Hz or more. The uncalibrated type is used when the phone has it, so that the system's own calibration cannot jump in flight; otherwise the calibrated type, and an accuracy change makes the compass ignored for 10 s.
4. GPS: ground velocity east and north, m/s, 1 Hz, with a validity flag. A GPS sample is used once, when its fix is new (the GPS time advances; the call of the module sits after the existing check that stops the calculations when the time has not advanced, because the calculation loop also runs for the vario and the map). Its time is the time of the calculation cycle that first sees it: the phone GPS reaches the program as NMEA text with no sensor-clock time and no arrival time is kept today, and its velocity is typically 0.2 to 1 s old. The module estimates the latency, within 0 to 1.5 s, which includes the jitter of the cycle.
5. Airspeed, optional: true airspeed in m/s from an instrument. LK8000 carries no uncertainty for it, so the module uses a constant (0.5 m/s plus a scale-error state of 5%). Absent for the phone alone.
6. The phone is fixed in the cockpit in any orientation; no alignment with the glider is asked.

Sensor events carry the sensor clock in nanoseconds, which does not necessarily share its origin with the program's monotonic clock (on many phones it counts time in suspend). At each sensor callback the module measures the offset between the two clocks (arrival time minus event time, minimum over a window); an offset that drifts or jumps is a fault, handled as a gap. Order is checked per sensor, since the three sensors are delivered interleaved. Sensor samples that overflow the module's buffer are a gap, never silently dropped.

## Outputs

1. Wind vector, as LK8000 stores it: speed in m/s, direction in degrees from which it blows.
2. Uncertainty: one standard deviation of the wind vector, the square root of the sum of the two component variances, m/s.
3. State: Off, Initializing, Valid, Held, Unavailable.
4. For diagnosis: estimated airspeed, heading, GPS latency, compass terms.

Publishing to the wind store: only in state Valid, at most once every 5 s (counted on the monotonic clock) while turning and once at the end of each turn. The module calls the store's slot_newEstimate with the calculation loop's local copies, under the flight-data lock and in the same critical section that re-reads the wind method; it never calls SetWindEstimate (its default quality is 6 and it writes the global data that the calculation thread overwrites at the end of the cycle). Quality is an integer from 1 to 5, from the uncertainty: at most 0.5 m/s is 5, 1.0 is 4, 1.5 is 3, 2.0 is 2, above 2.0 nothing is published. Quality 6 (which the store takes as a manual override) is never used. The store gives no protection: it takes any measurement into its average (a negative quality becomes a huge weight; only an average of 30 m/s or more is not copied to the wind in use). The module's own check is the only gate: finite components and a speed below 30 m/s, immediately before the call.
Confirmation: an estimate that differs from the wind in use by more than 3 m/s is published only after three consecutive estimates agree with it (nothing is published meanwhile), and nothing is published in the cycle in which the consistency check fails. The store cannot withdraw a measurement (a wrong one published just before leaving a thermal keeps most of its weight for the glide), so the rule is a confirmation, not a correction afterwards; whether a store function that withdraws the module's recent measurements is acceptable is a decision.

## Behaviour

1. Yaw rate: the rate of change of the heading is (gyroscope · accelerometer) / g, with g = 9.80665 m/s² and the accelerometer vector not normalised. This is mounting-free in a coordinated, level turn (the accelerometer points along the glider's own vertical axis, so projecting on it alone gives heading rate times the cosine of the bank, 0.82 at 35 degrees, and costs several m/s of wind error in the first half turn). Assumptions: coordinated, level; checked against the length of the accelerometer vector (about g divided by the cosine of the bank).
2. Heading comes from the gyroscope, started and corrected by the GPS ground track and the airspeed. The compass is used only in flight that is nearly straight and level (yaw rate under 2 degrees per second, the accelerometer length within 10% of g) and never in a turn: a compass levelled with the accelerometer reads heading wrongly in a bank (at the dip of Italy, 62 degrees, 43 degrees of error at 20 degrees of bank, and above 28 degrees of bank the reading no longer goes round the circle).
3. Whether the compass is needed at all in the phone-alone version is a decision (see Decisions). The deviation terms (constant, once and twice per turn) can only be learned in level flights on different headings, slowly.
4. Airspeed: with the phone alone, the module estimates it from the shape of the turn; the phone's bank angle is not used for it. With an instrument, the instrument's value is a measurement.
5. GPS latency: estimated; an unknown delay of 0 to 1 s must not break the limits of the criteria.
6. Initializing: from take-off until the glider has turned at least 90 degrees with the phone alone, or 45 degrees with an instrument airspeed. Turns in the first 120 s after take-off (on tow) are not counted.
7. Valid: the angle of turn above is a minimum, not a rule: the state becomes Valid, and the wind is published, only when the declared uncertainty is at most 1.0 m/s (provisional; a decision of the owner) and the turn minimum is met.
8. Held: when there is no valid estimate, or in straight flight, the last estimate stays in the module and its uncertainty grows: provisionally 1.0 m/s per minute and 1 m/s per 100 m of altitude change (the prototype shows that a wind that changes by 3 m/s in a minute is not seen in a glide and is not covered even so; the criterion uses 1.5 m/s). With an instrument airspeed the filter keeps estimating in straight flight; the state is still Held, the wind is not published.
8a. Instrument airspeed that is wrong but plausible (an offset, IAS sent as TAS, a unit error, a slow ramp, a value that stays after the instrument disconnects: the program never expires it): in a turn the instrument's airspeed must agree with the airspeed that the turn itself gives, within a fixed bound, otherwise the instrument is distrusted for a fixed time (60 s, no flapping) and the module continues as phone alone with the phone-alone turn minimum. An airspeed not refreshed for 3 s is absent. A single bad sample is dropped and counted; it never counts against the filter.
9. Reset: take-off and landing reset the module's state; the wind in use and the store are not touched. Nothing invented is ever published: with no valid estimate the wind stays as it was.
10. Wind faster than 30 m/s is rejected.
10a. Wind of 30 m/s or more is rejected and counted, the wind in use stays at the older, lower value: a pilot in a wave can meet it, so the owner decides whether the limit rises with the store's and whether a visible state "wind above limit" is shown.
11. Wind that changes with altitude and with time is not modelled: the module must say so by a larger uncertainty, not hide it.
12. An airspeed that changes around the circle (pilot or thermal, once per turn) causes a wind error of about half its amplitude, as in the circling method; the module does not claim to remove it.

## Edge cases

1. Missing gyroscope, accelerometer or magnetic sensor: Unavailable, no output, no crash; one message.
2. A magnetic field permanently outside 10 to 100 microtesla (magnetic mounts are common): the compass is ignored; the module carries on with the gyroscope and the GPS (and in the phone-alone case this is the normal way, see Decisions).
3. Samples with a missing value, infinite or out of range (angular rate above 35 rad/s, acceleration above 100 m/s²): dropped and counted.
4. Timestamps backwards or repeated: the sample is dropped. A gap in the sensors longer than 2 s: heading no longer trusted until the GPS and, if level, the compass bring it back.
5. GPS invalid or frozen: ignored; Held; resumes. A GPS speed jump above 40 m/s in one second is rejected; smaller outliers are handled by the statistical gate of the filter.
6. Magnetic disturbance that changes the direction of the field and not its size is not seen by a size check: the consistency of the compass with the gyroscope heading is the check.
7. Replay and simulator: idle (the zig-zag method is today idle in replay only; with real phone sensors and a simulated GPS the module would give a confident wrong wind, so the simulator is added).
7a. Two ports both set to Internal Inertial: the first is used, the second reports Unavailable. The device changed in flight, or the application paused: the module's buffer and state belong to the module, not to the port, and a gap rule applies after a resume (the owner decides whether to release the sensors on pause: see Decisions).
7b. A gyroscope or accelerometer stuck at a constant or at zero (the phone's sensors-off switch, a driver fault) while the GPS turns: no Valid estimate; Held or Unavailable.
7c. Messages to the pilot (reset, sensor missing): at most one per cause every 5 minutes, so a reset loop cannot flood the cockpit.
8. The phone moves in the cockpit (a step of 20 degrees of yaw or 15 of tilt): the uncertainty rises and the estimate recovers within 60 s.
9. Uncoordinated turn (5 degrees of sideslip in the turn): a small, constant shift is accepted and shown in the uncertainty.

## Standard flights for the tests

All generated in three dimensions: a three-axis gyroscope, accelerometer and magnetic field in the phone frame, a random mounting rotation per seed (at least these three: flat on the panel, upright in portrait, tilted 30 degrees and turned 20 degrees), 50 seeds per case; the limit must hold in at least 90% of them (the 90th percentile of the error). Left and right turns alternate between seeds.

S1 (gliders): 60 s of straight level flight at 36 m/s on a random heading, then three left turns at 28 m/s and 14 degrees per second (bank about 35 degrees, a speed step at the entry), then 60 s straight at 36 m/s on the heading reached. Wind 4 m/s east and 2 north, constant, no shear. Sample rates: gyroscope and accelerometer 50 Hz, compass 5 Hz, GPS 1 Hz. Noise: gyroscope 0.3 degrees per second per axis and a constant drift of 0.5 degrees per second per axis with a random sign, accelerometer 0.05 m/s², compass 2 degrees, GPS 0.3 m/s per axis, instrument airspeed 0.5 m/s. Compass in level flight: error = constant 3 degrees + first harmonic (5, minus 4 degrees) + second harmonic (1.5, minus 1 degree) of the true heading; in a bank: the real error of a compass levelled with the accelerometer, atan2(cos(bank)·cos(dip)·sin(heading) − sin(bank)·sin(dip), cos(dip)·cos(heading)), at dips of 62 and 67 degrees. GPS latency 0 unless stated. "After N degrees" counts the heading change since the start of the first turn.

## Acceptance criteria

Each becomes at least one test. Limits are provisional until the three-dimensional prototype confirms them.

1. Phone alone, S1: error at most 1.0 m/s after 360 degrees and at most 0.3 m/s after three turns (prototype: 0.51 and 0.15; at 90 degrees 3.6, at 180 degrees 1.2). The result does not depend on how the phone is mounted (prototype: flat, upright, tilted, within 0.1 m/s).
2. With an instrument airspeed, S1: at most 1.2 m/s after 90 degrees and at most 0.4 m/s after 360 degrees (prototype: 0.79 to 1.1 and 0.28).
3. Publishing point: at the moment the state first becomes Valid, the error is at most twice the declared uncertainty and the declared uncertainty is at most the publishing limit; the prototype needs the filter's own uncertainty multiplied by 2 (provisional factor) for this to hold in 90% of the runs, and then publishes the phone-alone wind after about 170 degrees of turn with a 90th-percentile error of 1.3 m/s, and the instrument version after about 90 degrees with 1.0 m/s; a full turn gives 0.5 m/s. These are the real figures of "faster than the circling method".
4. GPS latency of 0.5 s and of 1.0 s, unknown to the filter: the limits of criteria 1 and 2 hold (prototype, phone alone at 360 degrees: 0.49 and 0.72 m/s, but only if the module estimates the latency; without that, 1.4 m/s and a glide error of 1.1 m/s). With 1.0 s the reliability criterion is met in only 80% of the runs even with the factor 2: more work on the latency handling, or a larger factor.
5. Gyroscope drift 2 degrees per second and noise three times larger: error after three turns at most 0.6 m/s (prototype 0.21; 0.76 at 360 degrees). A compass deviation is of no concern to the phone-alone version, which in the prototype does not use the compass at all; with an instrument the compass is used only in level flight.
6. Compass error in a bank as in the standard flight, dips 62 and 67: the limits of criteria 1 and 2 hold, and the glide that follows the turns has error at most 0.6 m/s with an instrument and 1.0 m/s phone alone.
7. Reliability: at 90, 180 and 360 degrees and after three turns, the real error is at most twice the declared uncertainty, in at least 90% of the runs, on S1 and on every disturbed flight of these criteria (4, 5, 6 and 9 to 14), not only on S1.
8. Straight flight only: with the phone alone the state never becomes Valid; with an instrument the state is Held, nothing is published and the declared uncertainty is at least 1.5 m/s.
9. Wind that changes with altitude (1 m/s per 100 m in a 2 m/s climb): the declared uncertainty covers the real error (criterion 7). A wind that changes by 1.5 m/s during a 60 s glide: the same. (Prototype: a change of 3 m/s in 60 s is not seen in the glide, error 3.0 m/s, and no slowly growing uncertainty covers it: a real limit of the method.)
10. Airspeed that varies by plus and minus 2 m/s once per turn: the error is below 1.0 m/s and the declared uncertainty covers it.
11. Instrument airspeed with a scale error of 3 to 7%: error in the glide at most 0.6 m/s (prototype: 0.16 with a scale-error state in the filter; 1.9 m/s at 5% and 2.6 at 7% without it).
12. The phone moved (yaw step 20 degrees, tilt step 15 degrees) in a glide and in a turn: the uncertainty rises at once and the error is back inside the limits of criterion 1 within 60 s.
13. Magnetic disturbance that changes direction, and a field permanently outside 10 to 100 microtesla: wind error within the limits and no loss of the method.
14. Vibration and turbulence on the gyroscope and the accelerometer (noise three times S1) and a one-sample GPS outlier of 15 m/s: error at most 1.5 times the limits of criteria 1 and 2 (prototype at three times: 0.51 and 0.25; at eleven times it fails, 1.3 at 360 degrees and 0.8 after three turns with reliability met in 57 to 75%: the filter must adapt its measurement noise, or the limit of vibration is stated).
15. The wind LK8000 shows: after three turns of S1 in the instrument version, the wind in the store (the value in the wind values) is within 0.6 m/s of the truth; phone alone within 1.0 m/s. Quality 6 is never written; an estimate of 30 m/s or more never reaches the store.
16. Missing sensors: no gyroscope, no accelerometer, no magnetic sensor: each gives Unavailable, nothing published; no magnetic sensor alone does not stop the phone-alone version if the decision on the compass allows it.
17. Garbage: a million random, infinite, missing or out-of-range samples, in any order: no crash, no non-finite output, the uncertainty finite and positive.
18. Timestamps backwards, repeated or with a gap longer than 2 s, and a GPS spike of 100 m/s: handled as in the edge cases; the wind stays within 1 m/s of what it was.
19. Take-off and landing reset the module's state, do not touch the wind in use or the store. Turns in the first 120 s after take-off are not counted.
19a. Instrument airspeed wrong but plausible: a constant offset of 5 m/s, IAS sent as TAS at 2000 m, a unit error (knots read as m/s), a ramp of 0.1 m/s per second, a value frozen after disconnection: in each case the instrument is distrusted within 60 s and the wind error stays within the phone-alone limits, or the declared uncertainty covers it.
19b. Poisoned estimate: one estimate wrong by 10 m/s injected at quality 5, then correct ones, also when the turn ends right after the wrong one: the confirmation rule keeps it out, and the wind LK8000 shows stays within 1 m/s.
19c. Overflow and stuck sensors: a stall of the calculation loop for 5 s with the sensors running is a gap (the heading is not trusted afterwards until recovered); sensors stuck at zero or at a constant never give a Valid estimate.
19d. Clock offsets between the sensor clock and the program's clock of 0, 1 hour and a jump: handled as specified.
20. The six combinations of the two switches, and the cases of edge cases 7 and 7a: each does what the list above says, in a test of the logic that decides (Java-side subscription is checked by an instrumented test or by the logged list of subscriptions).
21. Integration: stored profiles with the existing values 0 to 4 read as before; a stored wind method outside 0 to 5 (for example -1, 6, 99 or text) is replaced by circling at load (today the value is read unchecked); an LK8000 older than this one, reading a profile saved with value 5, computes no automatic wind at all (no branch matches), which the release notes say; the existing tests give the same results; the module costs less than 200 microseconds per sample on the test machine, and on a real phone the battery and the load with the module on are measured and written in the pull request.

## Testing

1. Unit tests with doctest at the bottom of the .cpp files, as in the rest of LK8000; the synthetic generator is part of the test code, deterministic from the seed.
2. The test flights are made on purpose: the truth must be known. Recorded flights come with the recording step of the plan, compared with the wind that an instrument gives at the same moment.
3. The emulator suite of the fork (folder android-tests, Android 15 emulator, run in CI) already drives the phone: it sets the accelerometer with adb emu sensor set and the GPS with adb emu geo. It is the place for the Java-side criteria (which sensors are subscribed in each combination of the two switches, no crash when a sensor is absent, the method changed in flight) and for a phone-in-the-loop check that the module runs. It is not a place for the accuracy numbers: the timing of the commands is too coarse for the filter, so the limits are checked by the unit tests. Whether the emulator console also offers the gyroscope and the magnetic field is to be verified. Real sensors in a cockpit (vibration, mounting, magnetic mount) need a real phone, as the suite's own plan says.
4. The Condor simulator tests the instrument version only: its sentence carries the airspeed (true, as the driver comments), the wind Condor uses and the heading of the glider (which the driver does not read today).

## Touches on existing code

This is the real list, so that the size of the change to shared code is approved knowingly.
1. Defines.h: D_AUTOWIND_INERTIAL = 5, after the existing values, so that stored settings keep their meaning.
2. dlgWindSettings.cpp and dlgConfiguration.cpp: one more entry in each list, one translation token, and the help texts of the two dialogs.
3. Turning.cpp, line 376: today the wind store is read again when the altitude changes only for methods 1 to 3; the new value must be included, or the store is not re-read.
4. The device list, where "Internal" is special: its name is compared in PortConfig.h, device.cpp, dlgConfiguration.cpp, LKProfileResetDefault.cpp and devGeneric.h, and DeviceRegister.cpp fixes the first three positions ("must be second"). The new entry must go with these rules, and the places that compare the name must treat the new entry like Internal for ports and defaults.
5. InternalPort.cpp: today it subscribes only the pressure sensor; it must subscribe the three inertial sensors for the new device and release them.
6. NonGPSSensors.java: a sampling rate parameter (20 ms), the new sensors in the list of those subscribed, the uncalibrated magnetic type.
7. InternalSensors.cpp: write the empty functions that receive the rotation and the magnetic field; raw samples for the module in addition to the existing acceleration path, which averages over one second.
8. The device structure: callbacks for rotation and magnetic field, next to the acceleration one.
8a. The wind dialog: the method is changed before the manual wind is written, and the manual wind is written only when the pilot changed it.
8b. LKProfileLoad.cpp: a range check on the wind method at load (0 to 5, otherwise circling).
8c. The call of the module sits in the calculation loop after the check on the GPS time; it publishes with slot_newEstimate on the loop's local copies (as Turning.cpp 376 does for slot_Altitude), under the flight-data lock, re-reading the method in the same critical section.
8d. The three new native callbacks take no lock: they push into a fixed buffer owned by the module (static lifetime, not by the port or the device descriptor, which are destroyed when the device changes); an atomic flag says whether the module is active. The existing acceleration path, which takes the communication lock, stays as it is.
8e. NonGPSSensors.java: the sampling period is a parameter per sensor (the pressure sensor keeps its rate), and the field identifier needed by the callbacks is cached.
8f. A standalone test program for the core, built three times (address and undefined behaviour sanitizers, thread sanitizer, plain), and a continuous-integration job that fails the pull request. Today the unit tests are compiled into the application in debug and test builds and run at every start, also on the phone; there is no sanitizer anywhere and no job runs the tests. The long tests (stress, many seeds) stay outside the tests that run at start.
9. Side effect to avoid: subscribing the accelerometer makes the phone's acceleration available, which changes the source of the load factor (DoCalculationsGLoad.cpp, Heading.cpp, AverageClimbRate.cpp) and may switch on the acceleration drawing. The module reads the raw samples without feeding them to those parts, so that nothing visible changes; a test checks it.
10. The calculation loop: one call, active only in this method. The infobox tables. Everything else is new files in this folder.

## Decisions for the owner

1. The compass in the phone-alone version. The review found that the wind in turns is the same with the compass excluded; it serves the starting heading and the glide with an instrument. Recommended: not required for the phone alone (a magnetic mount does not disable the method); used only in level flight, mainly for the instrument version.
2. Saving the compass deviation between flights: recommended not in the first version (a stale file makes the start worse and nothing detects it; learning needs level flights anyway). If it is added later, the file rules are in SECURITY.md, last section.
3. The uncertainty at which an estimate is published: provisionally 1.0 m/s. A poor estimate stays in the store's average for minutes.
4. Paragliders and hang gliders: in or out of the first version.
5. One device entry or a single switch: a single switch (the wind method Inertial makes the existing "Internal" subscribe the sensors) would remove most of the two-switch table and of the special cases in the touches. The device entry stays only if the owner wants it.
6. The infobox shows two standard deviations (recommended) or one.
7. An instrument that sends its own heading: ignore it (recommended for the first version).
8. Names: the method, the device entry.

9. Wind of 30 m/s or more (wave flying): reject with a visible state, or raise the limit together with the store's.
10. Manual wind entered in Inertial mode: replaced by the next estimate (as with circling) or held for a time.
11. The stale wind in the glide: whether the uncertainty infobox is enough, or the Held state must change how the wind itself is shown (a change to the arrow and the wind infoboxes, outside this specification).
12. The sensors when the application is paused in flight (a call, another application): keep estimating (battery) or release (the estimate is lost each time).
13. A change to the wind store (a function that withdraws the module's recent measurements) is acceptable, or the module stays outside shared code and uses only the confirmation rule.
14. A hostile instrument that supplies both the GPS and the airspeed can lie consistently and no check in the module sees it: accepted as a stated residual risk (it already controls the position), or the phone's GPS is required for this method.
15. A separate test program and a CI job are new to this repository: acceptable for the upstream maintainers.

## Before approval

1. Done on 2026-12-30: the three-dimensional prototype (three-axis sensors, three mountings, latency, compass left out in turns, instrument scale error), with the numbers above; scripts and results in the Brain App vault. To redo after the decisions, and again on the C++ synthetic flights.
2. The owner's answers to the decisions.
