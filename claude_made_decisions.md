# Decisions Claude made on your behalf: crgpusamples

Technical decisions Claude made in crgpusamples' work where a spec left a
question open, laid out as the workspace's `claude_made_decisions.md`.
Newest at the top. Each entry is a call you can overturn; mark it and
Claude will revisit it.

Entry format:

```
## YYYY-MM-DD: <short title>
- **Repo / item:** <repo>, <TODO file and item>
- **Question:** what the spec left open
- **Decision:** what was chosen
- **Why:** the technical reason
- **Alternatives:** what else was considered, and why not
- **Undo cost:** how hard it is to reverse (trivial / local / crosses layers / changes public API)
- **Status:** open for review | approved | overturned (and what replaced it)
```

---

## 2026-12-18: M7a's framework, driven by its host: the entry, the host's calls, the input types, threads, head-less frames
- **Repo / item:** crgpusamples, `SAMPLES_TODO.md` M7a (card S122); prompt `prompts/crgpusamples_02_framework_host.md`, record `prompts/crgpusamples_02_record.md`
- **Question:** M7a names what the framework must do (the loop turned out, an exported entry, the framework's own input types, a key list, the camera's moves, look and attitude, features checked with a reason, one framework for a binary of every sample) and leaves the shapes open; rule 1's check (no `SDL_` in a `main.c`) and "a `main.c` changes only by its `main()` move" can't both hold for the 10 samples that used SDL.
- **Decision:** (1) The entry: `SAMPLE_ENTRY(Name) { ... return sample_entry_set(sample_entry_out, &desc, &callbacks, &state); }`, the old `main()`'s body with its state made `static` (set to its start by each call, one sample alive at a time), defining `sample_entry_<Name>` and, unless `SAMPLE_NO_MAIN`, the one-line `main()` that calls `sample_main()`. (2) The host's calls: `sample_host_parse`, `sample_host_create` (the surface by the host's callback, by native handles as `crgpu_surface_create()` takes them, or none: head-less, the frames drawn into an image of the framework's and still captured), `sample_host_frame`, `_resize`, `_key`, `_pointer`, `_attitude`, `_destroy`; `sample_main()` is the SDL host over them in `Framework/sample_sdl.c`, the only file with SDL. (3) Keys as Win32's virtual-key codes (`SAMPLE_KEY_*`), by meaning on the layout as SDL's keycodes and `OnKeyDown` are; a pointer event (down, up, move, and the extension's LOOK in radians); a key list in the desc (`keys`, `key_count`, `SAMPLE_CAMERA_KEY_BINDINGS`), printed by `--help`. (4) The camera takes `sample_key_event`, `sample_pointer_event` and `sample_camera_look()`; a host's touch moves arrive as the keys (rule 2) and its attitude as LOOK events, the framework turning the attitude's change into yaw and pitch. (5) Refusals: a host's lacks (`desc->needs`, `SAMPLE_HOST_NEEDS_FULLSCREEN` for Fullscreen) and the adapters' features, each with a line for the person (`reason`). (6) Threads: `sample_thread.h`, a thread, mutex, semaphore, atomic int and clock over POSIX threads, Win32's on Windows. (7) Each `main.c`'s one change also swaps each SDL name for the framework's, one for one (the user's choice, 2026-12-18), so the rule 1 check bans SDL as written.
- **Why:** (1) keeps each `main.c`'s body as it was (its desc, callbacks and state lines), as Microsoft's `Main.cpp` stays two lines; a function-static state outlives the entry, which a host driving frames needs. (2) one path for desktop and app, as M7a asks; head-less frames let the tests and the single binary run with no window, on any machine, and their captures matched the windowed ones byte for byte. (3) the originals read virtual keys; meaning, not position, is what SimpleCamera's `'W'` is. (6) an app links no SDL; the platform's threads are what Microsoft's samples use.
- **Alternatives:** a sample state allocated by the framework (a size and an init hook in the entry): more lines changed in each `main.c`. Keeping SDL's threads (the check allowing them): the app would link SDL3 for four calls. Scancodes for the camera (as before): a position the original doesn't read; the difference is only on a non-QWERTY layout. A host that pumps its events inside the frame call (for the scripted keys' order): the host's own queue (`push_scripted_key`) keeps the desktop's order exactly, the framework's queue serves a host without one.
- **Undo cost:** local (crgpusamples' framework and the samples' entries; no library above or below).
- **Status:** open for review
- **Revised 2026-12-18 (02b):** (2) and (4)'s attitude became `sample_host_look(app, yaw, pitch)`, turns about the screen's own up and right axes, after the iPhone showed the attitude's yaw and pitch (taken with Y vertical, in CoreMotion's Z-vertical frame, whatever the screen's orientation) inverted or wrong; only the host knows how the screen is held. `sample_host_check()` added, and `sample_host_create` copies the paths it keeps (argv borrowed for the call: the iPhone's captures failed on freed argv). Keys per mode (the user's choice): `sample_desc::key_only_with`, an array beside `keys` (a field in `sample_key_binding` would have made every sample's positional initializers warn), and `sample_host_key_active()`.
