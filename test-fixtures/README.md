# Wire-format fixtures

Golden bytes pinning the `WireFrame` CBOR layout the Rust LiveLink UDP
sink emits. Used by the UE plugin's `CborReader` unit tests to verify it
parses real sender output, not just hand-rolled examples.

## Files

| File | Purpose |
| --- | --- |
| `sample-frame.cbor.bin` | Full frame: 52 weights with several non-zero, emotion + body present, 16 bytes of PCM. |
| `sample-frame-minimal.cbor.bin` | Minimal frame: zero weights, empty audio, no emotion, no body. Exercises optional-field-absent path. |
| `expected.json` | Human-readable description of what a correct parser must produce from `sample-frame.cbor.bin`. |
| `fixture-gen/` | Tiny standalone Cargo crate that regenerates the binaries from `atomr-agents-avatar-core` via path dep. |

## Regenerating

After any wire-format change in `crates/avatar-core/src/wire.rs`:

```bash
cd test-fixtures/fixture-gen
cargo run
```

This writes the `.cbor.bin` and `expected.json` files into the parent
directory.

## Using from the UE plugin tests

Once UE5 is available, write a unit test that:

1. Loads `sample-frame.cbor.bin` into a `TArray<uint8>`.
2. Feeds it to `FAtomrAvatarLiveLinkSource::ParseAndPush` (or the
   subset that just decodes — split it out if needed for testability).
3. Asserts the decoded `weights[ArkitBlendshape::JawOpen]` equals
   `0.75`, etc., matching `expected.json`.
