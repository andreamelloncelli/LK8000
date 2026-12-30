# InertialWind: wind from the phone's inertial sensors

Status: draft functional specification, not approved. No code yet.
Branch: feature/inertial-wind, from develop. The security specification is SECURITY.md in this folder.
Numbers in the acceptance criteria come from a simulation of the planned filter (ideal sensors with typical phone noise). They are targets for the synthetic flights of the tests and are to be re-measured on recorded real flights.

## Purpose

Estimate the wind while the glider turns, using the gyroscope, accelerometer and compass of the phone together with the GPS, and give it to LK8000 like the other automatic wind methods. It must be faster than the circling method (which needs a full circle) and must tell how reliable the estimate is.

## Scope

In:
1. A new wind calculation method, "Inertial", one more value of the existing setting (today: manual, circling, zig-zag, both, external).
2. A new entry in the device list, next to "Internal", for the phone with its inertial sensors; Android only.
3. A calculation core that knows nothing about Android or LK8000: it receives numbers and returns a wind and its uncertainty.
4. One new infobox showing the uncertainty of the wind (a later step of the plan, specified here so the core outputs it).

Out of this specification: recording the sensors to a file; attitude from the S100 or other instruments; any change to the circling and zig-zag methods; the Condor simulator (see Testing).

## What the pilot sees

1. Wind settings: a sixth choice in "automatic wind", named "Inertial". Choosing it switches off the circling and zig-zag calculations, as the "external" choice does today. Choosing any other value leaves the module idle: no calculation and no sensor read beyond what LK8000 reads today.
2. Device settings: a new device, "Internal Inertial" (name to be confirmed), used instead of "Internal". It reads the same phone, plus gyroscope and magnetic field at full rate. On platforms without these sensors the entry does not exist.
3. Wind: the estimate appears in the existing wind values and arrow, as for the other automatic methods. It enters through the same function that the other methods use (SetWindEstimate), with a quality value derived from the uncertainty.
4. Uncertainty infobox: "plus or minus" the wind speed unit of the pilot; dashes when there is no estimate.
5. When a sensor is missing the pilot is told once, with a short message, and the method does nothing.

## Inputs, with units

All timestamps are from one monotonic clock, in nanoseconds. The core receives plain numbers.

1. Gyroscope: angular rate vector, rad/s, in the phone's axes, 20 Hz or more (50 Hz asked).
2. Accelerometer: specific force vector, m/s², in the phone's axes, same rate.
3. Magnetic field: vector, microtesla, in the phone's axes, 5 Hz or more.
4. GPS: ground velocity vector, m/s east and north, 1 Hz, with a validity flag.
5. Airspeed, optional: true airspeed in m/s with its uncertainty, from an instrument. Absent for the phone alone.

The phone may be mounted in any position and orientation, fixed in the cockpit; the module does not ask for alignment with the glider.

## Outputs, with units

1. Wind vector: speed in m/s and direction in degrees from which it blows, as LK8000 already stores it.
2. Uncertainty: one standard deviation of the wind vector, m/s.
3. State: Off, Initializing, Valid, Held, Unavailable.
4. For diagnosis only: estimated airspeed (m/s), heading (degrees), compass deviation terms (degrees).

## Behaviour

1. Initializing: from take-off until the glider has turned at least 90 degrees with the phone alone, or 45 degrees with an instrument airspeed. No wind is published in this state.
2. Valid: the estimate is refreshed while turning, once per GPS update.
3. Held: in straight flight the last estimate stays in use and its uncertainty grows with time; with an instrument airspeed the filter keeps estimating in straight flight, still with a growing uncertainty because the compass deviation cannot be seen there.
4. Phone alone: the airspeed is estimated by the module from the shape of the turn. The bank angle of the phone is not used to get it.
5. The compass is trusted little in a banked turn (every magnetic compass reads wrongly there). In turns the heading comes from the gyroscope, corrected slowly by the compass and the GPS.
6. The compass deviation of the cockpit (constant, once per turn, twice per turn) is learned during the flight and used in the glide that follows.
7. At take-off and at landing the wind and the airspeed are reset; the compass deviation is kept. At the end of a flight the deviation can be saved and read at the next start, if the pilot allows it (see the persistence criterion).
8. The uncertainty is conservative: it must not be smaller than the real error (acceptance criterion 6).
9. A wind faster than 50 m/s is rejected as implausible.
10. The module never sets the wind to zero or to an invented value: when it has no valid estimate, the wind in use stays what it was.

## Edge cases

1. Missing gyroscope or magnetic sensor: state Unavailable, no output, no crash.
2. Invalid GPS: GPS updates are ignored; the state becomes Held, then the estimate resumes.
3. Samples with a missing value, infinite or out of range (angular rate above 35 rad/s, acceleration above 100 m/s², field outside 10 to 100 microtesla): dropped.
4. Timestamps going backwards or repeated: the sample is dropped. A gap in the sensors longer than 2 s: the heading is no longer trusted until the compass and the GPS bring it back.
5. A ground speed that jumps by more than 40 m/s in one second: the sample is rejected.
6. Magnetic disturbance (field magnitude 30% away from its recent median): the compass sample is ignored.
7. Replay and simulator: the module is idle, as the zig-zag method is today.
8. The phone moved in the cockpit: the uncertainty rises and the estimate recovers by itself.

## Acceptance criteria

Each criterion becomes at least one test on synthetic flights (deterministic seeds). Standard flight S1: circling at 28 m/s with 14 degrees per second and gliding at 36 m/s, wind 4 m/s east and 2 m/s north, compass deviation made of 3, 5, minus 4, 1.5 and minus 1 degrees, compass noise 2 degrees, gyroscope noise 0.3 degrees per second and drift 0.5, GPS noise 0.3 m/s. "Error" is the length of the wind vector error. Runs: 50 seeds; the limit must hold in at least 90% of them.

1. Phone alone, S1: error at most 1.0 m/s after 360 degrees of turn and at most 0.5 m/s after three turns.
2. With an instrument airspeed (noise 0.5 m/s), S1: at most 1.0 m/s after 90 degrees and at most 0.4 m/s after 360 degrees.
3. A first-harmonic deviation of 10 degrees: phone alone, error after three turns at most 0.6 m/s.
4. Gyroscope drift 2 degrees per second and noise three times larger: error after three turns at most 0.6 m/s.
5. Glide after circles: with an instrument airspeed, error 60 s after the last turn at most 0.6 m/s; phone alone, the held estimate at most 1.0 m/s, with an uncertainty that only grows.
6. Reliability: at 90, 180 and 360 degrees and after three turns, the real error is at most twice the declared uncertainty (phone alone and with the instrument).
7. Straight flight only: with the phone alone the state never becomes Valid; with an instrument airspeed the declared uncertainty stays at 1.5 m/s or more.
8. Compass error in a banked turn (a reading error proportional to the tangent of the bank, 15 degrees at 35 degrees of bank): phone alone, error after three turns at most 1.0 m/s.
9. No gyroscope: state Unavailable, nothing published.
10. Garbage: a million random, infinite, missing or out-of-range samples, in any order: no crash, no non-finite output, the uncertainty stays finite and positive.
11. Timestamps backwards, repeated or with a gap longer than 2 s: handled as in the edge cases, the estimate recovers.
12. A one-sample GPS spike of 100 m/s: the wind stays within 1 m/s of what it was.
13. Take-off and landing reset the wind and the airspeed and keep the deviation.
14. Persistence: with a deviation saved from a previous flight, the error after 90 degrees is at least 30% smaller than without. A file that is corrupted, truncated, of the wrong version or with values out of range is ignored and the flight starts as without a file.
15. Integration: with another wind method selected the module does not run and no extra sensor is subscribed; with "Inertial" selected the circling and zig-zag calculations are off; stored profiles with the existing values (0 to 4) read as before; the existing tests give the same results.
16. Cost: one update at 50 Hz takes less than 200 microseconds on the machine that runs the tests (a stand-in for the phone).

## Testing

1. Unit tests in the module, doctest, at the bottom of the .cpp files as in the rest of LK8000. The synthetic flight generator is part of the test code: circles and glides in a known wind, with a chosen deviation, noise, drift and compass turning error, from a fixed seed.
2. The test flights are made on purpose, not recorded: the truth must be known.
3. Recorded flights come with the recording step of the plan, compared with the wind that an instrument gives at the same moment (the S100 gives its own wind).
4. The Condor simulator is not enough: its driver gives the indicated airspeed and the wind Condor uses, and nothing on attitude or compass. It can test the instrument version only.

## Touches on existing code

1. Defines.h: D_AUTOWIND_INERTIAL = 5, after the existing values, so that stored settings keep their meaning.
2. The two dialogs that list the wind methods: one more entry, one translation token.
3. The device list: one more entry, next to "Internal"; Java side: subscribe to the gyroscope and the magnetic field only when this device is selected.
4. The calculation loop: one call, active only in this method.
5. Everything else is new files in this folder.

## Open points

1. Final names of the method and of the device entry.
2. Whether saving the deviation at the end of the flight is in the first version (criterion 14) or later.
3. Whether the uncertainty infobox is in the first version.
