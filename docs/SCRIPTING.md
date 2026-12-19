# Control Midi Fadester from scripts and other programs

The obs-websocket 5 vendor API, its events and the in-process procs. For the shared mix setup, see [Set up the shared mix for MIDI](../README.md#set-up-the-shared-mix-for-midi). [Back to the README](../README.md).

Midi Fadester registers an obs-websocket 5 vendor API. Call it with `CallVendorRequest`, `vendorName` `"midi-fadester"`. Values are floats from 0.0 to 1.0. Slot ids are stable strings: `crossfader`, `fader_1` … `fader_8`, `master`, `fx_1` … `fx_8`.

| Request | Does |
|---|---|
| `get_state` | Returns everything: version, Studio Mode, the active layout, the MIDI device, the controller apps present (`apps`) and all 18 slots with their job, value, readout and availability. |
| `set_fader_value` | Moves a slot to a value. On a T-bar, `release: true` finishes the throw; `release: false` with `value: 0` cancels it. |
| `nudge_fader` | Adds a delta, for endless encoders and dials. |
| `auto_fade` | Fades a slot to a value over 50 to 20 000 ms. |
| `set_slot` | Gives a slot a job, with the same fields as the dialog. Unknown names come back as an error sentence, never as a silent no-op. |
| `load_profile` | Loads a controller layout: `apc40mk2`, `apcminimk2`, `midimix`, `nanokontrol2`, `launchcontrolxl` or `generic`. Replaces all 18 slots. |
| `get_catalog` | Lists scenes, layers (including `has_internal_opacity` and `opacity_slot` ownership), audio sources, filters and their numeric settings with ranges and current values, so a client can build pickers and explain internal layer opacity. |
| `reset_fx` | Clean / All FX Off, instant or over a timed ramp. |
| `mix_reply` | Accepts a shared mix provider's reply only while its matching request UUID is pending. The response includes `accepted`. |
| `presence` | A controller app says it is connected to OBS, so the Fadester Desk dock can say "Stream Deck connected". See [Presence](#presence). |
| `tbar_read`, `tbar_move`, `tbar_release` | OBS's Studio Mode T-bar for Fadester's apps: read it, move it, let go of it at Program or back at Preview. See [The T-bar](#the-t-bar). |
| `fill_from_scene` | Fills empty channel faders 1–8 from a scene's video sources (`scene`, Program when left out), bottom first, as strips that follow the scene in Program; `all: true` also refills the *Show or hide a layer* strips. Returns `scene`, `filled` and `status` (`ok`, `no_empty_strips`, `no_video_layers`), or `scene_not_found`. |

| Event | When |
|---|---|
| `vjster_action` | The APC40's and Fadester Desk dock's video speed, play / pause and loop controls (`vjster.speed.step`, `vjster.speed.reset`, `vjster.speed.set`, `vjster.playPause`, `vjster.loop.video`; see [APC40 mkII pads](APC40.md)). |
| `fader_changed` | A value changes, at most 30 times a second per slot. Fields: `slot`, `value`, `display_value` and `origin` (`midi`, `ui`, `api`, `auto_fade` or `obs`). |
| `state_changed` | A job, device, layout or Studio Mode changes. |

```json
{
  "op": 6,
  "d": {
    "requestType": "CallVendorRequest",
    "requestId": "fade-cam-in",
    "requestData": {
      "vendorName": "midi-fadester",
      "requestType": "auto_fade",
      "requestData": { "slot": "fader_2", "to": 1.0, "ms": 1500 }
    }
  }
}
```

- Validation errors come back inside `responseData` as `{ "error": "...", "comment": "..." }`, with a sentence that names the fix, for example *Slot 'fader_9' does not exist. Valid slots: crossfader, fader_1 .. fader_8, master, fx_1 .. fx_8.*
- If obs-websocket is not loaded, Midi Fadester logs one line and keeps working from MIDI.
- Other plugins inside the same OBS do not need the websocket: Midi Fadester registers the procs `midi_fadester_get_slot_value` and `midi_fadester_set_fader_value` and the signal `midi_fadester_fader_changed` on OBS's global handlers.
- The full contract, with every field and the rules both sides follow, is [API-CONTRACT.md](https://github.com/jbrick2070/streamdeck-fadester/blob/main/API-CONTRACT.md) in the Stream Deck repository.

## Presence

Fadester for OBS (in the Stream Deck app or OpenDeck) and Fadester Companion tell Midi Fadester that they are connected to OBS, so the Fadester Desk dock can show one quiet line such as *Stream Deck connected · Fadester Companion connected*, and does not warn about a missing MIDI controller that nobody chose.

```json
{ "vendorName": "midi-fadester", "requestType": "presence",
  "requestData": { "app": "streamdeck", "version": "1.7.0", "ttlMs": 10000 } }
```

- `app` (required): `"streamdeck"`, `"opendeck"` or `"companion"`, exactly.
- `version` (optional): the sender's version, a string (checked, not stored).
- `ttlMs` (optional): how long this hello counts, in milliseconds. Clamped to 3000–30000; 10000 when left out.
- The sender calls it **at least every `ttlMs / 2`** while it is connected to OBS (Fadester's own apps send every 5 s with `ttlMs` 20000, so one or two late hellos do not make them lapse), starting right after it connects. Nothing is needed when it disconnects: the app counts as present until `ttlMs` after its last hello, so the dock may keep showing an app for up to `ttlMs` after it quits.
- The reply is `{ "ok": true, "app": "...", "ttlMs": <as clamped>, "version": "<Midi Fadester's version>", "instance": "<one id per OBS run>" }`, plus `"tbar": 1` when the T-bar requests are registered (see [The T-bar](#the-t-bar)), and from 1.9.1 on `midi` and `apps` (below). A bad request gets `"ok": false` with `error`, `comment` (the same sentence) and `error_code`: `invalid_app`, `invalid_version` or `invalid_parameter` (a `ttlMs` that is not a number).
- From 1.9.1 on the reply also has `midi` (`{ "name": "APC40 mkII", "connected": true }`, the controller chosen or open) and `apps`, the same as `get_state`'s, so a sender's status light needs no second request.
- `get_state` reports who is present now under `apps`: `{ "streamdeck": true, "opendeck": false, "companion": true }` (from 1.9.1 on). Fadester Companion's Controller light reads it.
- Presence is about the app, not hardware: a Stream Deck app with no device plugged in still says hello. Midi Fadester 1.5.1 and older do not know the request, so obs-websocket answers it with a failed status; senders ignore that.

## The T-bar

Three requests let Fadester for OBS and Fadester Companion work OBS's Studio Mode T-bar from inside OBS, where Midi Fadester can see every way a throw ends. They are registered only from 1.7.0 on, and `presence` says `"tbar": 1` when they are.

Positions are whole slider ticks, 0 to 1023, as OBS's slider has them. Numbers must be whole (`5` or `5.0`, not `5.5`). A throw is named by the app that starts it: `throw` is a string of 1 to 64 characters, such as a UUID.

| Request | Parameters | Does |
|---|---|---|
| `tbar_read` | `fence` (optional, `true` or `false`) | Reads the T-bar. With `fence: true` it first raises the epoch. The reply adds `tick` and `max`. |
| `tbar_move` | `epoch`, `throw`, `from` 0–1023, `to` 1–1023 (not equal to `from`) | Moves the slider from `from` to `to`, as a hand would. From 0 it starts the transition and opens the throw under that name. |
| `tbar_release` | `epoch`, `throw`, `from` 1–1023, `end`: `"take"` or `"cancel"` | Lets go at that end, as a hand would: `take` (the transition finishes, Preview goes to Program), `cancel` (Program stays as it was). A slider not yet in that end's zone (921–1023 for `take`, 1–102 for `cancel`) is put at 1023 or 1 first; one already in it is let go where it is. The reply's `tick` is where OBS left the slider (0). |

Every answer has `ok` and `epoch`, the fence counter as it was when the request came in (two exceptions: a fenced read answers with the value it raised it to, and a read that started the list of used names over answers with the value that raised it to; see The throw below). One exception: a request that arrives while OBS is unloading Midi Fadester gets only `ok: false` and `error_code: "shutting_down"`. An answer worked out in OBS (every `ok` answer and the refusals `tbar_moved`, `tbar_no_throw`, `tbar_no_studio_mode`, `tbar_no_slider`, `tbar_busy`, `tbar_no_start`, and usually `tbar_unconfirmed`) also has `throw` (the name of the throw Midi Fadester has open, or `""`), `active` (whether the transition on OBS's output 0 is running) and `cursor` (how far it is, 0 to 1), and `tick` when it moved or read the slider. The other answers (`tbar_stale`, `tbar_timeout`, `shutting_down`, `missing_parameter`, `invalid_parameter`, `tbar_nested`) carry none of these. Most are given before the request reaches OBS. Some also come from OBS's thread, still without these: `tbar_stale` for a move or release that found the list of used names full (see The throw below), one still queued when the list started over, or one whose epoch the list starting over made old while it ran; `shutting_down` when OBS began to close while the request ran; and `tbar_nested`, for a request whose turn came while another one was still in a call into OBS, so it did not run.

- **The epoch.** One counter for the OBS run. A move or release names the epoch of the app's latest read. One that reaches Midi Fadester after a fenced read has raised the epoch is refused (`tbar_stale`) before it can act; one that came in before the raise may still run, before the fenced read itself does, as requests run in the order they came in. The list of used names starting over (see The throw below) also raises it, and then a move or release already on its way is refused `tbar_stale` too. So it is the fenced read's `ok` answer that proves nothing the app sent before it can still move the T-bar: by then every earlier request has run or been refused. A read answered `tbar_nested` proves nothing: the app reads again.
- **The throw.** Midi Fadester keeps the throw that is open and its name. A move from 0 opens a new one. A move from above 0, and every release, must name the open throw, or it is refused (`tbar_no_throw`); a move from above 0 while no throw is open and a transition is running (someone dragged the T-bar) opens one under the name it gives, if that name has not been open before. A name is used once: a throw that ended is not taken back under its old name, and a move from 0 under a name that was open before is refused (`tbar_no_throw`). After a first move answered `tbar_unconfirmed`, treat its name as spent, also if no throw opened, and take a new name for the next throw: the app cannot tell whether Midi Fadester recorded the name. Names stay refused when a fenced read raises the epoch. Midi Fadester keeps about a million names; when that list is full and no throw is open, it starts over and raises the epoch in the same step: every move or release sent under the old epoch is refused `tbar_stale`, also one already on its way, so every app reads again and goes by what that read shows (a read that starts the list over answers with the raised epoch). From then on only names used since are refused. The throw ends the moment anything else touches the slider or the transition: a hand on the slider, Midi Fadester's own MIDI T-bar, another transition, Studio Mode, a scene collection change, OBS closing.
- Refused requests leave nothing written, with two exceptions: a first move answered `tbar_no_start` wrote the slider for a moment, then put it back and called OBS's cancel; and `tbar_unconfirmed` may follow a write (see below). An app that gets `tbar_moved` or `tbar_no_throw` lets go: the T-bar is someone else's.

| `error_code` | Meaning | Written? |
|---|---|---|
| `tbar_moved` | The slider is not at `from`; `actual` says where it is | no |
| `tbar_no_throw` | No throw of that name is open | no |
| `tbar_no_studio_mode` | Studio Mode is off | no |
| `tbar_no_slider` | Studio Mode is on, and OBS's T-bar slider was not recognised, or is disabled | no |
| `tbar_busy` | Another transition, or a MIDI throw, is under way, or OBS is changing scene collection | no |
| `tbar_no_start` | A move from 0 where Preview and Program show the same scene, or OBS did not start the transition (put back) | no, or briefly, then put back |
| `tbar_stale` | `epoch` is not the current one | no |
| `tbar_timeout` | OBS did not take the request within 150 ms | no |
| `shutting_down` | OBS is closing | no |
| `missing_parameter`, `invalid_parameter` | A parameter is missing or not valid; the comment names it | no |
| `tbar_nested` | Another T-bar request was still in the middle of a call into OBS (another plugin ran an event loop there), so this one did not run. It can answer a read too, and never proves a fence: read again. A move or release answered this way did not run, but an app may treat it as unclear and send a fenced read next | no |
| `tbar_unconfirmed` | The request did not end cleanly, and the slider may have been written (another plugin acted from inside OBS's T-bar code, OBS took more than 300 ms more, or OBS began to close). A request that OBS had started and that ran out of time gets it too, even if it had written nothing yet (a read too) | maybe |

After `tbar_unconfirmed`, the app does not know where the T-bar is or whether its throw is still open: a request OBS had already started may still finish after the answer. It sends a fenced read before anything else and goes by what that read shows (`throw`, `tick`, `active`). If it was a first move, the app treats its name as spent and takes a new name for its next throw.

**What Midi Fadester cannot rule out.** OBS 33 has no call that acts only on a transition its caller has checked: OBS's own cancel acts on whatever transition is on output 0 when it runs. Two moments of a first move (`tbar_move` from 0) are affected, each a few instructions long on OBS's own thread:

- When OBS did not start the transition, Midi Fadester puts the slider back and calls OBS's cancel only if no transition has started since and output 0 still holds the same transition, not running. Another plugin that starts a transition from another thread in the instant between that check and the cancel could have it cancelled. Whenever something has changed, the cancel is not called: the answer is `tbar_unconfirmed`, and OBS's T-bar is left to the operator (drag it and let go near the bottom to put it back).
- When OBS swapped in a scene's own transition, Midi Fadester sets that transition's position itself, on the transition it checked; a transition put on output 0 since is never touched. If that same transition is stopped and started again from another thread in that instant, the answer is `tbar_unconfirmed`.

Fadester's own apps start no transitions from another thread; these moments matter only with another plugin that does.
