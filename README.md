# Atomr Avatar Live Link (UE5 plugin)

`AtomrAvatarLiveLink` is an Unreal Engine 5.7 plugin that receives
ARKit-52 facial blendshapes (plus optional audio, timecode, emotion,
and body-rig hints) from the [atomr-agents](https://github.com/rustakka/atomr-agents)
Rust harness and pushes them into UE5's Live Link system as a face
animation subject named **`AtomrAvatar`**. Drive a MetaHuman by binding
the subject to a `LiveLinkFaceAnim` in the character's `AnimBlueprint`.

> Engine version: **5.7.0**
> Platforms: Win64, Linux
> Status: beta — face curves fully implemented; audio sink stubbed
> (see [Known limitations](#known-limitations)).

---

## Install

1. Copy this whole directory into your project at
   `<UEProject>/Plugins/AtomrAvatarLiveLink/`.
   ```
   MyProject/
     MyProject.uproject
     Plugins/
       AtomrAvatarLiveLink/
         AtomrAvatarLiveLink.uplugin
         Source/
         Resources/
   ```
2. Regenerate project files
   (`Right-click .uproject → Generate Visual Studio project files`
   on Windows; `./GenerateProjectFiles.sh` if you build from source).
3. Open the project. If prompted to rebuild missing modules, click
   **Yes** — the plugin compiles as part of your project's build.
4. **Editor → Plugins**, search "Atomr", confirm
   *Atomr Avatar Live Link* is enabled, restart if it isn't.

The plugin depends on these UE5 plugins (all stock):
`LiveLink`, `LiveLinkInterface`, `UdpMessaging`.

## Wire it up

1. **Window → Virtual Production → Live Link**
2. In the Live Link panel: **+ Source → Atomr Avatar UDP**
   - Default port is **6666** (UDP, listens on `0.0.0.0`).
   - To change the port, edit the saved source's connection string to
     `port=7777` (or whatever) under the row's expand-arrow.
3. The subject **`AtomrAvatar`** should appear in green once the
   harness starts sending. The status column reports
   `Listening — N frames OK, M dropped`.
4. Bind it in your MetaHuman face `AnimBlueprint`:
   - Add a **Live Link Pose** node.
   - Set *Subject* = `AtomrAvatar`.
   - Set *Role* = `Basic`.
   - Wire the *Output Pose* into the existing face rig — the
     plugin sends the 52 weights as `PropertyValues` named with
     the canonical ARKit identifiers (e.g. `jawOpen`,
     `mouthSmileLeft`); MetaHuman face curves already use those
     exact names.

## Drive it from the Rust side

In your `atomr-agents` harness, configure the `livelink` provider:

```toml
[avatar.livelink]
host = "127.0.0.1"   # or the UE5 host's IP on your LAN
port = 6666
```

(See `crates/avatar-provider-livelink` for the sender — the exact
TOML key path may differ in your harness config.)

## Wire format (binding contract)

Each UDP datagram is one full message; the plugin does not reassemble
across packets. Layout:

```
┌────┬───────────────────────────┐
│  N │  CBOR(WireFrame)          │
└────┴───────────────────────────┘
  4B           N bytes
```

`N` is a **little-endian u32**. The payload is one CBOR map (RFC 8949)
with these text-string keys:

| key        | type         | required | notes                                                              |
|------------|--------------|----------|--------------------------------------------------------------------|
| `version`  | u16          | yes      | must equal `1`                                                     |
| `timecode` | map          | yes      | `hours` u8, `minutes` u8, `seconds` u8, `frames` u8, `frame_rate` u8 |
| `audio`    | map          | yes      | `samples_s16le` (array of u8 — see note), `sample_rate_hz` u32, `channels` u8 |
| `weights`  | array of 52 f32 | yes   | ARKit canonical order — see `Private/AtomrAvatarLiveLinkSource.cpp` |
| `emotion`  | map          | no       | `valence`, `arousal`, `anger`, `surprise`, `tension` (all f32). Absent (key not present) when not set; never null. |
| `body`     | map          | no       | `curves: map<string, f32>`. Absent when not set.                  |

Authoritative source of truth:
[`atomr-agents/crates/avatar-core/src/wire.rs`](https://github.com/rustakka/atomr-agents/blob/main/crates/avatar-core/src/wire.rs).

**Audio encoding gotcha.** `Vec<u8>` in Rust + `ciborium` + `serde_derive`
serializes through `serialize_seq`, which produces a CBOR **array** of
small unsigned integers (major type 4), NOT a CBOR **byte string**
(major type 2). The plugin's decoder accepts both so a future sender
that opts into `serde_bytes::ByteBuf` keeps working.

## Configuration

| Knob          | Default | How to change                                                        |
|---------------|---------|----------------------------------------------------------------------|
| Subject name  | `AtomrAvatar` | Edit `FAtomrAvatarLiveLinkSource::SubjectName` (`.cpp`) and rebuild. |
| UDP port      | `6666`  | Connection string `port=NNNN` in the Live Link panel, or pass to ctor. |
| Bind address  | `0.0.0.0` | Edit `FUdpSocketBuilder` call in `AtomrAvatarLiveLinkSource.cpp`.   |
| Recv buffer   | 4 MiB   | Same as above (`.WithReceiveBufferSize`).                            |

## Known limitations

This plugin was written without access to a UE5 SDK build environment,
so the following items are best-effort against published 5.x docs and
should be sanity-checked once you can compile against UE 5.7 headers:

- **Audio path is a stub.** `EnqueueAudio` is intentionally a no-op
  with TODO breadcrumbs explaining the
  `USoundWaveProcedural` + `AsyncTask(ENamedThreads::GameThread, …)`
  wiring needed to actually play the PCM out. Face curves work without
  it.
- **Source factory auto-discovery.** Live Link source factories
  (`ULiveLinkSourceFactory` UCLASSes) have been auto-discovered by the
  Live Link editor module since UE 4.23. If 5.7 changed that, the
  module's `StartupModule()` is where you'd add an
  `IModularFeatures::Get().RegisterModularFeature(...)` call. Search
  for the `TODO: verify against UE 5.7 headers` comments.
- **`BuildCreationPanel` signature.** Returning `SNullWidget::NullWidget`
  is the documented "no UI, just create on click" path on 5.x. If
  Epic refactored the factory API in 5.7, you'll get a compile error
  on `FOnLiveLinkSourceCreated` and need to update the override.
- **`LiveLinkAnimationCore` module.** The plugin depends on it because
  the upstream doc requested it; we don't currently use any types from
  it (face curves go through `FLiveLinkBaseRole`/`StaticData`/`FrameData`).
  Safe to drop from `Build.cs` if your engine version doesn't ship it.
- **Editor-only modules.** `Build.cs` only pulls in `LiveLinkEditor`/
  `UnrealEd` when `Target.bBuildEditor` is true. Cooked runtime
  builds register the source via UCLASS reflection alone.
- **No unit tests in plugin source.** The CBOR decoder is exercised
  manually against ciborium output; consider adding an automation test
  (`IMPLEMENT_SIMPLE_AUTOMATION_TEST`) that feeds it the byte stream
  the Rust round-trip tests produce.

## File map

```
AtomrAvatarLiveLink.uplugin           — plugin manifest
Source/AtomrAvatarLiveLink/
  AtomrAvatarLiveLink.Build.cs        — module build rules
  Public/
    AtomrAvatarLiveLinkModule.h       — IModuleInterface + log category
    AtomrAvatarLiveLinkSource.h       — ILiveLinkSource header
    AtomrAvatarLiveLinkSourceFactory.h — UCLASS factory header
  Private/
    AtomrAvatarLiveLinkModule.cpp     — IMPLEMENT_MODULE
    AtomrAvatarLiveLinkSource.cpp     — UDP recv + CBOR decode + LL push
    AtomrAvatarLiveLinkSourceFactory.cpp — factory implementation
    CborReader.h                      — minimal header-only CBOR decoder
Resources/
  Icon128.png.placeholder             — drop a real 128x128 PNG here
```

## License

Apache-2.0 OR MIT, matching the atomr-agents workspace.
