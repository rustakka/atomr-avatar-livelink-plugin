//! Emits a deterministic AvatarFrame as the exact bytes the LiveLink UDP
//! sink would put on the wire, plus a JSON description of what a correct
//! parser must produce. The UE plugin's CborReader unit tests can load
//! `sample-frame.cbor.bin` and check their decoded values against
//! `expected.json` — a golden fixture pinning the wire format.
//!
//! Regenerate after any wire-format change:
//!
//!   cd test-fixtures/fixture-gen && cargo run
//!
//! Output files land in `../` (the test-fixtures directory).

use std::path::PathBuf;

use atomr_agents_avatar_core::{
    encode_frame, ArkitBlendshape, AudioChunk, AvatarFrame, BlendshapeWeights, BodyRigHint,
    EmotionVector, SmpteTimecode,
};
use serde_json::json;

fn out_dir() -> PathBuf {
    let manifest = env!("CARGO_MANIFEST_DIR");
    PathBuf::from(manifest).join("..")
}

fn weights_array(w: &BlendshapeWeights) -> Vec<f32> {
    w.as_array().to_vec()
}

fn sample_frame() -> AvatarFrame {
    let mut weights = BlendshapeWeights::zero();
    weights.set(ArkitBlendshape::JawOpen, 0.75);
    weights.set(ArkitBlendshape::MouthSmileLeft, 0.40);
    weights.set(ArkitBlendshape::MouthSmileRight, 0.40);
    weights.set(ArkitBlendshape::BrowInnerUp, 0.25);
    weights.set(ArkitBlendshape::EyeBlinkLeft, 0.10);

    AvatarFrame {
        timecode: SmpteTimecode::from_frame_index(180, 60), // 00:00:03:00 @ 60fps
        audio: AudioChunk {
            samples_s16le: (1..=16u8).collect(), // 8 stereo samples → 16 bytes
            sample_rate_hz: 16_000,
            channels: 1,
        },
        weights,
        emotion: Some(EmotionVector {
            valence: 0.40,
            arousal: 0.20,
            anger: 0.00,
            surprise: 0.10,
            tension: 0.00,
        }),
        body: Some(BodyRigHint::new().with("CTRL_pose_lean", 0.20)),
    }
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let out = out_dir();
    std::fs::create_dir_all(&out)?;

    let frame = sample_frame();
    let bytes = encode_frame(&frame).expect("encode");

    let bin_path = out.join("sample-frame.cbor.bin");
    std::fs::write(&bin_path, &bytes)?;
    println!("wrote {} ({} bytes)", bin_path.display(), bytes.len());

    let len_prefix_le = &bytes[0..4];
    let cbor_body = &bytes[4..];
    let declared_len = u32::from_le_bytes([
        len_prefix_le[0],
        len_prefix_le[1],
        len_prefix_le[2],
        len_prefix_le[3],
    ]) as usize;
    assert_eq!(declared_len, cbor_body.len(), "length-prefix sanity");

    let expected = json!({
        "framing": {
            "total_bytes": bytes.len(),
            "length_prefix_le_u32": declared_len,
            "cbor_payload_bytes": cbor_body.len(),
        },
        "wire_format_version": atomr_agents_avatar_core::WIRE_FORMAT_VERSION,
        "wireframe": {
            "version": 1,
            "timecode": {
                "hours": frame.timecode.hours,
                "minutes": frame.timecode.minutes,
                "seconds": frame.timecode.seconds,
                "frames": frame.timecode.frames,
                "frame_rate": frame.timecode.frame_rate,
                "rendered": frame.timecode.format(),
            },
            "audio": {
                "sample_rate_hz": frame.audio.sample_rate_hz,
                "channels": frame.audio.channels,
                "samples_s16le_byte_count": frame.audio.samples_s16le.len(),
                "samples_s16le_bytes": frame.audio.samples_s16le,
                "encoding_note": "ciborium serialises Vec<u8> via serialize_seq (no #[serde(with = \"serde_bytes\")] annotation), so this appears as a CBOR array of small unsigned ints — NOT a CBOR byte string. The UE CborReader handles both.",
            },
            "weights_arkit52": weights_array(&frame.weights),
            "weights_named": {
                "jawOpen": frame.weights.get(ArkitBlendshape::JawOpen),
                "mouthSmileLeft": frame.weights.get(ArkitBlendshape::MouthSmileLeft),
                "mouthSmileRight": frame.weights.get(ArkitBlendshape::MouthSmileRight),
                "browInnerUp": frame.weights.get(ArkitBlendshape::BrowInnerUp),
                "eyeBlinkLeft": frame.weights.get(ArkitBlendshape::EyeBlinkLeft),
            },
            "emotion": {
                "valence": 0.40,
                "arousal": 0.20,
                "anger": 0.00,
                "surprise": 0.10,
                "tension": 0.00,
            },
            "body_curves": { "CTRL_pose_lean": 0.20 },
        },
        "expected_parser_behavior": [
            "Read 4 bytes as u32 little-endian length prefix; rest is CBOR payload of that length.",
            "Top-level CBOR is a map with text-string keys.",
            "Map key 'version' must equal 1; reject otherwise.",
            "Map key 'timecode' is a map; consume hours/minutes/seconds/frames/frame_rate as u8.",
            "Map key 'audio' is a map; samples_s16le may be a CBOR byte string OR a CBOR array of ints.",
            "Map key 'weights' is a CBOR array of EXACTLY 52 floats in canonical ARKit order.",
            "Map keys 'emotion' and 'body' are optional (key absent when None) — never present as CBOR null.",
            "Unknown map keys must be skipped (forward compatibility)."
        ]
    });

    let json_path = out.join("expected.json");
    std::fs::write(&json_path, serde_json::to_string_pretty(&expected)? + "\n")?;
    println!("wrote {}", json_path.display());

    // A second fixture: minimal frame with no emotion/body, to exercise the
    // optional-field-absent code path.
    let minimal = AvatarFrame {
        timecode: SmpteTimecode::from_frame_index(0, 60),
        audio: AudioChunk::empty_voice(),
        weights: BlendshapeWeights::zero(),
        emotion: None,
        body: None,
    };
    let minimal_bytes = encode_frame(&minimal).expect("encode minimal");
    let minimal_path = out.join("sample-frame-minimal.cbor.bin");
    std::fs::write(&minimal_path, &minimal_bytes)?;
    println!(
        "wrote {} ({} bytes)",
        minimal_path.display(),
        minimal_bytes.len()
    );

    Ok(())
}
