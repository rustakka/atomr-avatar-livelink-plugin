# smoke-sender

Bypasses the full STT → cognition → TTS → sync pipeline and ships
synthetic `AvatarFrame`s straight at the LiveLink UDP sink, so you can
smoke-test the UE plugin without standing up an LLM or TTS backend
first.

## Build

```bash
cd /home/cognect/source/atomr-avatar-livelink-plugin/tools/smoke-sender
cargo build --release
```

Binary lands at `target/release/atomr-avatar-livelink-smoke`.

## Run

```bash
./target/release/atomr-avatar-livelink-smoke \
  --target 127.0.0.1:6666 \
  --rate 60 \
  --duration 30
```

Flags:

| Flag | Default | Meaning |
| --- | --- | --- |
| `--target` | `127.0.0.1:6666` | UE5 plugin's UDP host:port |
| `--rate` | `60` | Frames/second to send |
| `--duration` | `30` | Seconds before exit (ignored with `--forever`) |
| `--forever` | off | Stream until Ctrl-C |
| `--quiet` | off | Suppress per-second progress lines |

## What the synthesised frames contain

- `jawOpen` — 1 Hz sine in `[0.0, 0.8]`. Mouth opens and closes once per second.
- `mouthSmileLeft`/`mouthSmileRight` — 0.3 Hz sine in `[0.0, 0.4]`. Slow corner-lift.
- `eyeBlinkLeft`/`eyeBlinkRight` — snaps to `1.0` for 200 ms once every 4 s.
- All other 47 weights — zero.
- SMPTE timecode advances at the configured frame rate.
- `audio` is empty PCM (the UE plugin's audio path is currently a stub).
- `emotion` and `body` are `None` (exercises the optional-absent CBOR path).

## What success looks like in UE5

1. UE editor open, `AtomrAvatarLiveLink` plugin enabled, source added on the matching port.
2. MetaHuman in the level with `Face_AnimBP` wired to subject `AtomrAvatar` (role `Basic`).
3. Play-in-Editor running.
4. Subject `AtomrAvatar` turns green in **Window → Virtual Production → Live Link**.
5. MetaHuman jaw opens/closes once per second; eyes blink every 4 s.

## When you outgrow this

Once the UE side is proven, write a real driver crate that constructs
an `AvatarHarnessBuilder::new().with_inference(...).with_tts(...).build()`
and pipe its frames through `LiveLinkSink` instead. The harness wiring
pattern is documented in
`/home/cognect/source/atomr-agents/crates/avatar-harness/tests/end_to_end.rs`.
