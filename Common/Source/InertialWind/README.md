# InertialWind: wind from the phone's inertial sensors

Status: functional specification, version 2 (after the first independent review), not approved. No code yet.
Branch: feature/inertial-wind, from develop. The security specification is SECURITY.md in this folder.
Numbers marked "provisional" come from the prototype filter and must be re-set with the three-dimensional prototype (listed in "Before approval") before the specification is approved.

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
6. A manual wind entry in Inertial mode behaves as with the circling method: it is the wind in use until the next published estimate replaces it.

## Inputs, with units and time

1. Gyroscope: angular rate vector, rad/s, phone axes, requested at 50 Hz (a sampling period of 20 ms; today the code asks for the fastest rate and has no rate parameter, so one is added).
2. Accelerometer: specific force vector, m/s², phone axes, same rate.
3. Magnetic field: microtesla, phone axes, 5 Hz or more. The uncalibrated type is used when the phone has it, so that the system's own calibration cannot jump in flight; otherwise the calibrated type, and an accuracy change makes the compass ignored for 10 s.
4. GPS: ground velocity east and north, m/s, 1 Hz, with a validity flag. The time of a GPS sample is its arrival time on the monotonic clock: the phone GPS reaches the program as NMEA text and carries no sensor-clock time, and its velocity is typically 0.2 to 1 s old. The module estimates this latency, within 0 to 1.5 s.
5. Airspeed, optional: true airspeed in m/s from an instrument. LK8000 carries no uncertainty for it, so the module uses a constant (0.5 m/s plus a scale-error state of 5%). Absent for the phone alone.
6. The phone is fixed in the cockpit in any orientation; no alignment with the glider is asked.

Sensor events carry the sensor clock (monotonic, nanoseconds). GPS and instrument samples carry the arrival time on the same clock.

## Outputs

1. Wind vector, as LK8000 stores it: speed in m/s, direction in degrees from which it blows.
2. Uncertainty: one standard deviation of the wind vector, the square root of the sum of the two component variances, m/s.
3. State: Off, Initializing, Valid, Held, Unavailable.
4. For diagnosis: estimated airspeed, heading, GPS latency, compass terms.

Publishing to the wind store: only in state Valid, at most once every 5 s while turning and once at the end of each turn. Quality from the uncertainty: at most 0.5 m/s is quality 5, 1.0 is 4, 1.5 is 3, 2.0 is 2; above 2.0 nothing is published. Quality 6 (which the store takes as a manual override and which erases the older measurements) is never used. The module's plausibility limit is the store's: an estimate of 30 m/s or more is rejected.

## Behaviour

1. Yaw rate: the rate of change of the heading is (gyroscope · accelerometer) / g, with g = 9.80665 m/s² and the accelerometer vector not normalised. This is mounting-free in a coordinated, level turn (the accelerometer points along the glider's own vertical axis, so projecting on it alone gives heading rate times the cosine of the bank, 0.82 at 35 degrees, and costs several m/s of wind error in the first half turn). Assumptions: coordinated, level; checked against the length of the accelerometer vector (about g divided by the cosine of the bank).
2. Heading comes from the gyroscope, started and corrected by the GPS ground track and the airspeed. The compass is used only in flight that is nearly straight and level (yaw rate under 2 degrees per second, the accelerometer length within 10% of g) and never in a turn: a compass levelled with the accelerometer reads heading wrongly in a bank (at the dip of Italy, 62 degrees, 43 degrees of error at 20 degrees of bank, and above 28 degrees of bank the reading no longer goes round the circle).
3. Whether the compass is needed at all in the phone-alone version is a decision (see Decisions). The deviation terms (constant, once and twice per turn) can only be learned in level flights on different headings, slowly.
4. Airspeed: with the phone alone, the module estimates it from the shape of the turn; the phone's bank angle is not used for it. With an instrument, the instrument's value is a measurement.
5. GPS latency: estimated; an unknown delay of 0 to 1 s must not break the limits of the criteria.
6. Initializing: from take-off until the glider has turned at least 90 degrees with the phone alone, or 45 degrees with an instrument airspeed. Turns in the first 120 s after take-off (on tow) are not counted.
7. Valid: the angle of turn above is a minimum, not a rule: the state becomes Valid, and the wind is published, only when the declared uncertainty is at most 1.0 m/s (provisional; a decision of the owner) and the turn minimum is met.
8. Held: when there is no valid estimate, or in straight flight, the last estimate stays in the module and its uncertainty grows: provisionally 0.5 m/s per minute and 1 m/s per 100 m of altitude change. With an instrument airspeed the filter keeps estimating in straight flight; the state is still Held, the wind is not published.
9. Reset: take-off and landing reset the module's state; the wind in use and the store are not touched. Nothing invented is ever published: with no valid estimate the wind stays as it was.
10. Wind faster than 30 m/s is rejected.
11. Wind that changes with altitude and with time is not modelled: the module must say so by a larger uncertainty, not hide it.
12. An airspeed that changes around the circle (pilot or thermal, once per turn) causes a wind error of about half its amplitude, as in the circling method; the module does not claim to remove it.

## Edge cases

1. Missing gyroscope, accelerometer or magnetic sensor: Unavailable, no output, no crash; one message.
2. A magnetic field permanently outside 10 to 100 microtesla (magnetic mounts are common): the compass is ignored; the module carries on with the gyroscope and the GPS (and in the phone-alone case this is the normal way, see Decisions).
3. Samples with a missing value, infinite or out of range (angular rate above 35 rad/s, acceleration above 100 m/s²): dropped and counted.
4. Timestamps backwards or repeated: the sample is dropped. A gap in the sensors longer than 2 s: heading no longer trusted until the GPS and, if level, the compass bring it back.
5. GPS invalid or frozen: ignored; Held; resumes. A GPS speed jump above 40 m/s in one second is rejected; smaller outliers are handled by the statistical gate of the filter.
6. Magnetic disturbance that changes the direction of the field and not its size is not seen by a size check: the consistency of the compass with the gyroscope heading is the check.
7. Replay and simulator: idle (the zig-zag method is today idle in replay only).
8. The phone moves in the cockpit (a step of 20 degrees of yaw or 15 of tilt): the uncertainty rises and the estimate recovers within 60 s.
9. Uncoordinated turn (5 degrees of sideslip in the turn): a small, constant shift is accepted and shown in the uncertainty.

## Standard flights for the tests

All generated in three dimensions: a three-axis gyroscope, accelerometer and magnetic field in the phone frame, a random mounting rotation per seed (at least these three: flat on the panel, upright in portrait, tilted 30 degrees and turned 20 degrees), 50 seeds per case; the limit must hold in at least 90% of them (the 90th percentile of the error). Left and right turns alternate between seeds.

S1 (gliders): 60 s of straight level flight at 36 m/s on a random heading, then three left turns at 28 m/s and 14 degrees per second (bank about 35 degrees, a speed step at the entry), then 60 s straight at 36 m/s on the heading reached. Wind 4 m/s east and 2 north, constant, no shear. Sample rates: gyroscope and accelerometer 50 Hz, compass 5 Hz, GPS 1 Hz. Noise: gyroscope 0.3 degrees per second per axis and a constant drift of 0.5 degrees per second per axis with a random sign, accelerometer 0.05 m/s², compass 2 degrees, GPS 0.3 m/s per axis, instrument airspeed 0.5 m/s. Compass in level flight: error = constant 3 degrees + first harmonic (5, minus 4 degrees) + second harmonic (1.5, minus 1 degree) of the true heading; in a bank: the real error of a compass levelled with the accelerometer, atan2(cos(bank)·cos(dip)·sin(heading) − sin(bank)·sin(dip), cos(dip)·cos(heading)), at dips of 62 and 67 degrees. GPS latency 0 unless stated. "After N degrees" counts the heading change since the start of the first turn.

## Acceptance criteria

Each becomes at least one test. Limits are provisional until the three-dimensional prototype confirms them.

1. Phone alone, S1: error at most 1.0 m/s after 360 degrees and at most 0.5 m/s after three turns.
2. With an instrument airspeed, S1: at most 1.0 m/s after 90 degrees and at most 0.4 m/s after 360 degrees.
3. Publishing point: at the moment the state first becomes Valid, the error is at most twice the declared uncertainty and the declared uncertainty is at most the publishing limit; with the phone alone this happens after the first 360 degrees at the latest.
4. GPS latency of 0.5 s and of 1.0 s, unknown to the filter: the limits of criteria 1 and 2 hold, or looser limits that the prototype justifies and the owner accepts.
5. A first-harmonic compass deviation of 10 degrees: phone alone, error after three turns at most 0.6 m/s. Gyroscope drift 2 degrees per second and noise three times larger: the same limit.
6. Compass error in a bank as in the standard flight, dips 62 and 67: the limits of criteria 1 and 2 hold, and the glide that follows the turns has error at most 0.6 m/s with an instrument and 1.0 m/s phone alone.
7. Reliability: at 90, 180 and 360 degrees and after three turns, the real error is at most twice the declared uncertainty, in at least 90% of the runs, on S1 and on every disturbed flight of these criteria (4, 5, 6 and 9 to 14), not only on S1.
8. Straight flight only: with the phone alone the state never becomes Valid; with an instrument the state is Held, nothing is published and the declared uncertainty is at least 1.5 m/s.
9. Wind that changes with altitude (1 m/s per 100 m in a 2 m/s climb): the declared uncertainty covers the real error (criterion 7). A wind that changes by 3 m/s during the glide: the same.
10. Airspeed that varies by plus and minus 2 m/s once per turn: the error is below 1.0 m/s and the declared uncertainty covers it.
11. Instrument airspeed with a scale error of 3 to 7%: error in the glide at most 0.6 m/s.
12. The phone moved (yaw step 20 degrees, tilt step 15 degrees) in a glide and in a turn: the uncertainty rises at once and the error is back inside the limits of criterion 1 within 60 s.
13. Magnetic disturbance that changes direction, and a field permanently outside 10 to 100 microtesla: wind error within the limits and no loss of the method.
14. Vibration and turbulence on the gyroscope and the accelerometer (band-limited noise, 10 times S1) and a one-sample GPS outlier of 15 m/s: error at most 1.5 times the limits of criteria 1 and 2.
15. The wind LK8000 shows: after three turns of S1 in the instrument version, the wind in the store (the value in the wind values) is within 0.6 m/s of the truth; phone alone within 1.0 m/s. Quality 6 is never written; an estimate of 30 m/s or more never reaches the store.
16. Missing sensors: no gyroscope, no accelerometer, no magnetic sensor: each gives Unavailable, nothing published; no magnetic sensor alone does not stop the phone-alone version if the decision on the compass allows it.
17. Garbage: a million random, infinite, missing or out-of-range samples, in any order: no crash, no non-finite output, the uncertainty finite and positive.
18. Timestamps backwards, repeated or with a gap longer than 2 s, and a GPS spike of 100 m/s: handled as in the edge cases; the wind stays within 1 m/s of what it was.
19. Take-off and landing reset the module's state, do not touch the wind in use or the store. Turns in the first 120 s after take-off are not counted.
20. The six combinations of the two switches: each does what the list above says, in a test of the logic that decides (Java-side subscription is checked by an instrumented test or by the logged list of subscriptions).
21. Integration: stored profiles with the existing values 0 to 4 read as before; value 5 on a platform or version that does not know it falls back to circling; the existing tests give the same results; the module costs less than 200 microseconds per sample on the test machine, and on a real phone the battery and the load with the module on are measured and written in the pull request.

## Testing

1. Unit tests with doctest at the bottom of the .cpp files, as in the rest of LK8000; the synthetic generator is part of the test code, deterministic from the seed.
2. The test flights are made on purpose: the truth must be known. Recorded flights come with the recording step of the plan, compared with the wind that an instrument gives at the same moment.
3. The Condor simulator tests the instrument version only: its sentence carries the airspeed (true, as the driver comments), the wind Condor uses and the heading of the glider (which the driver does not read today).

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

## Before approval

1. A three-dimensional prototype (three-axis sensors, mounting, latency, compass error in a bank) that re-sets the provisional numbers above.
2. The owner's answers to the decisions.
