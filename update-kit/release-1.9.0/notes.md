**Midi Fadester tells you when a newer version is out.** Once a day, Midi Fadester 1.9.0 asks GitHub for the number of its newest version, and shows a line with a **Download** button when there is a newer one. Six fixes from a code review make OBS close and run more cleanly. Visual Sidechain is part of Midi Fadester and is 1.9.0 too.

Close OBS before installing. Needs OBS Studio 33.0.0 or newer, on 64-bit Windows or macOS 13.0 or newer.

### New
- **Update check:** when a newer version is out, one line with a **Download** button in **Tools → Midi Fadester** and on the Fadester Desk dock; nothing otherwise. It sends one request to GitHub at most once a day, for the newest version's number, and nothing else; GitHub sees your IP address, as with any web page. Turn it off with **Check for updates once a day** on the **Advanced** tab.

### Fixed
- **Closing OBS:** a crossfader move that arrives while OBS closes no longer reaches OBS's main window after it is gone.
- **APC40 mkII lights and mix requests:** sent outside the video thread's work, so a slow MIDI driver or app no longer holds up OBS's video.
- **First fader move:** the fade filter is made when a strip is set up, not on the first move.
- **Visual Sidechain:** removing a filter can no longer crash on a late audio buffer; a shader filter whose audio analysis can't start says so and draws without audio.
- **Blackout:** after a fade back, the black source is let go at once, also with the dock hidden.

The full list is in [docs/RELEASES.md](https://github.com/jbrick2070/midi-fadester/blob/main/docs/RELEASES.md). The Mac package is unsigned and not notarized; the README's Install section says how to open it.

Found a bug? Report it on [GitHub Issues](https://github.com/jbrick2070/midi-fadester/issues).
