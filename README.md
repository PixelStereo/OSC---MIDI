<p align="center"><img src="assets/midi-osc.png" width="92" alt=""></p>
<h1 align="center">Midi&lt;-&gt;Osc</h1>
<p align="center"><strong>Route MIDI notes from your Interface2 converter to the software you use.</strong><br>
Receive note events over OSC. Send them to a MIDI port or give each note its own OSC address.</p>

<p align="center">
<a href="https://github.com/PixelStereo/OSC---MIDI/actions/workflows/release.yml"><img alt="Build and test status" src="https://github.com/PixelStereo/OSC---MIDI/actions/workflows/release.yml/badge.svg"></a>
<a href="LICENSE"><img alt="AGPL v3" src="https://img.shields.io/badge/license-AGPL--3.0-474747"></a>
</p>

<!-- release-downloads:start -->
[**Downloads**](https://github.com/PixelStereo/OSC---MIDI/releases) · macOS Apple Silicon and Intel · Windows x64 · Linux x64 · Raspberry Pi 64-bit

Direct download links will appear here after the first complete release.
<!-- release-downloads:end -->

[Connect Interface2](#connect-interface2) · [Map notes](#map-notes) · [Record and loop](#record-and-loop) · [Build from source](docs/build.md)

## What goes in and what comes out

Interface2 sends MIDI note data inside OSC messages over UDP. Midi&lt;-&gt;Osc reads the channel, note number and velocity. Choose **MIDI** to play an instrument in your DAW, or **OSC** to control another application using addresses you define.

For example, map input note 60 to MIDI note 72 on channel 2 or to the OSC address `/scene/intro`. One row handles both press and release.

| From Interface2 | MIDI output | OSC output |
|---|---|---|
| `/OSCNOTEON 9 60 105` | Note On · channel 2 · note 72 · velocity 105 | `/scene/intro 105` |
| `/OSCNOTEOF 9 60 42` | Note Off · channel 2 · note 72 · release velocity 42 | `/scene/intro 0` |

The input currently supports **OSC Note On and Note Off**. Direct MIDI input, Control Change and Pitch Bend are outside this version’s scope.

## Connect Interface2

1. Set the converter’s OSC destination to the IP address of the computer running Midi&lt;-&gt;Osc. The default UDP port is **3002**. Use `127.0.0.1` only when the sender runs on the same computer.
2. Match the input channel to the first number in the incoming message. The default is **9**. The app uses that number exactly as received.
3. Select your output.
   - **MIDI** — choose an output port. On macOS and Linux, you can select the virtual Midi&lt;-&gt;Osc port as an input in your DAW. On Windows, choose an existing MIDI output.
   - **OSC** — enter the receiver’s IP address and UDP port. The default is `127.0.0.1:1234`.
4. Hold **Test** on a row to send velocity 100, then release it. This tests the output independently of Interface2. Trigger the corresponding input on the converter to check the complete route.

## Map notes

Select a row, click **Learn**, then trigger the input you want to assign. Set the OSC address, output note and MIDI channel. Choose **Global** to follow the main output channel (10 by default), or choose **1–16** for an individual route. Export your mapping to reuse it in another setup.

The meter holds the last velocity until a release arrives. A Note On with velocity zero also releases the note. If a release is missing, use the release button at the bottom of the window before changing destinations. The optional repeat filter suppresses consecutive identical Note On values on each row.

## Record and loop

Click **REC** to capture up to 30 seconds of incoming events before mapping. Click **Stop** to finish early. Each non-empty take is saved automatically as a timestamped JSON file under your Documents folder in `DrumBridge/Recordings`.

- **Replay** uses the current mapping and the original timing. Live input remains active.
- **Loop** repeats the entire take, including silence. Clear the checkbox to finish the current pass or click **Stop** to end playback immediately.
- **Save and open** let you keep a copy and reload it later.
- **Export MIDI** writes a standard MIDI file with the current output notes and channels. Unmapped notes keep their original number on the global channel.

## Troubleshooting

**Port unavailable?** Close any other receiver using the same UDP port or change the port at both ends. The app retries automatically.

**Test works but the converter does not?** Check the destination IP, UDP port, input channel and note mapping. The release address ends in a single F, exactly as in `/OSCNOTEOF`.

[Build instructions](docs/build.md) · [Report an issue](https://github.com/PixelStereo/OSC---MIDI/issues) · [License](LICENSE)
