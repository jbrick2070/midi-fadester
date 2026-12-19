**Fadester Companion can show which controller is working.** Midi Fadester 1.9.1 tells the suite's apps which MIDI controller is open and whether Fadester for OBS in the Stream Deck app or OpenDeck is connected, so Fadester Companion's **Controller** light can name it. Nothing else changes. Visual Sidechain is part of Midi Fadester and is 1.9.1 too.

Close OBS before installing. Needs OBS Studio 33.0.0 or newer, on 64-bit Windows or macOS 13.0 or newer.

### New
- **For the suite's apps:** the `presence` reply now carries the MIDI controller (`midi`: name, connected) and the apps present (`apps`: Stream Deck, OpenDeck, Fadester Companion); `get_state` lists the apps too. See [Presence](https://github.com/jbrick2070/midi-fadester/blob/main/docs/SCRIPTING.md#presence).

The full list is in [docs/RELEASES.md](https://github.com/jbrick2070/midi-fadester/blob/main/docs/RELEASES.md). The Mac package is unsigned and not notarized; the README's Install section says how to open it.

Found a bug? Report it on [GitHub Issues](https://github.com/jbrick2070/midi-fadester/issues).
