# Drone Coach

A practice plug-in for singers and string players. It plays a plucked drone and shows your pitch against pure intervals, in cents.

**Try it in the browser:** https://mehmoodzafar.github.io/drone-coach/

## The plug-in

- VST3 and standalone on Windows and Linux. VST3, AU and standalone on macOS. Built with JUCE 9.0.7.
- Put it on a voice or instrument track. It passes your sound through, adds the drone, and draws your pitch.
- Not signed yet, so Windows and macOS will warn you the first time.

## What is tested on every push

- Strings are in tune (under 3 cents) at 44.1, 48 and 96 kHz.
- No clicks found in 20 seconds while a knob moves 4 times a second, with buffers of 32, 128 and 512 samples.
- The click finder is tested too: it has to find a click that was put in on purpose. It can miss very small ones (steps under about 0.02).
- Processor load, and the slowest single block against the time it had.
- [pluginval](https://github.com/Tracktion/pluginval) at strictness 10 on Windows, macOS and Linux.

The numbers are in the [latest build](https://github.com/mehmoodzafar/drone-coach/actions).

## Build it

```
cmake -S plugin -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

## Files

- `plugin/Engine.h`: the sound and the pitch reading. No JUCE in it, no allocation while playing.
- `plugin/Plugin.cpp`: the plug-in and its window.
- `docs/core.js`: the same engine for the browser page.

Built with Claude Code. Licence: AGPL-3.0, as JUCE asks for open source plug-ins.
