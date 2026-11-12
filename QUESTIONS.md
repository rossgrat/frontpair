# Hardware checks

The implementation uses a capture helper and virtual loopback driver.
The earlier aggregate-device questions do not describe this design.
The [design record](PLUGIN.md) preserves the experiment that ruled out capture inside the driver.

Microphone consent requires the user-session helper's application identity.
The earlier terminal capture test established capture with the terminal's permission, not unattended operation.
Keep the following checks open until tested with the named equipment.

## C. Signal path

Use the iD14 with rekordbox playing a track:

- Confirm that inputs 11+12 carry left and right loopback audio in order.
- Compare levels before and after the bridge for clipping or attenuation.
- Confirm stereo at the receiving call.
- Exclude `DAW 1+2` from the loopback mix so call audio does not feed back.
- Confirm that rekordbox and the helper can use the interface together without disturbing monitoring or headphone cue.
- Exercise both supported sample rates and rate changes.

## D. Microphone and mix

Use an analog source on iD14 input 1 to establish the input-to-loopback path before testing the microphone:

- Confirm that the analog input reaches the selected loopback mix.
- Identify which mixer faders set microphone and music balance.
- Check the chosen microphone's gain and phantom-power requirements.

## E. Reliability

Use the iD14, rekordbox, and call software:

- Run for an hour and listen for clicks or drift.
- Unplug and reconnect the interface during capture.
- Start and stop a call, then change its input device.
- Exercise display sleep, system sleep, and wake.
- Start the helper through its login agent and confirm that microphone permission works after restart.
- Use logs to distinguish missing input, denied permission, and a stalled audio path.
