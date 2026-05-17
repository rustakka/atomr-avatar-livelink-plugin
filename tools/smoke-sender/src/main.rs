//! Bypasses the full STT/cognition/TTS pipeline and ships synthetic
//! AvatarFrames straight at the LiveLink UDP sink, so the UE plugin
//! end-to-end can be smoke-tested without standing up an LLM or TTS
//! backend.
//!
//! Run examples:
//!
//!   cargo run -- --target 127.0.0.1:6666 --rate 60 --duration 30
//!   cargo run -- --target 192.168.1.42:6666 --forever
//!
//! What the sender does each frame:
//!
//! - `jawOpen` follows a 1 Hz sine in `[0.0, 0.8]` — the mouth opens
//!   and closes once per second. Easy to eyeball.
//! - `eyeBlink{Left,Right}` snaps to `1.0` for 200 ms once every 4 s.
//! - `mouthSmileLeft/Right` rides a 0.3 Hz sine in `[0.0, 0.4]`.
//! - SMPTE timecode advances at the configured frame rate.
//! - Audio chunk is empty (`AvatarFrame::neutral` has zero PCM).
//!
//! What this proves when it works:
//!
//! 1. The atomr-agents-avatar-provider-livelink sink is sending bytes.
//! 2. The UE plugin's UDP receiver is binding to the right port.
//! 3. The CBOR decoder is parsing the WireFrame correctly.
//! 4. The 52-name ARKit static data matches the MetaHuman face curves.
//! 5. Per-frame weight push lands in the LiveLink panel and animates
//!    the MetaHuman face.

use std::net::SocketAddr;
use std::time::{Duration, Instant};

use atomr_agents_avatar_core::{
    ArkitBlendshape, AvatarFrame, AvatarSink, BlendshapeWeights, SmpteTimecode,
};
use atomr_agents_avatar_provider_livelink::{LiveLinkConfig, LiveLinkSink};
use clap::Parser;
use tokio::sync::mpsc;

#[derive(Parser, Debug)]
#[command(
    name = "atomr-avatar-livelink-smoke",
    about = "Send synthetic AvatarFrames at a LiveLink UDP receiver (UE5 plugin) for smoke-testing."
)]
struct Args {
    /// UDP host:port the UE5 plugin is listening on.
    #[arg(long, default_value = "127.0.0.1:6666")]
    target: SocketAddr,

    /// Frame rate (Hz). MetaHuman face is happy at 30 or 60.
    #[arg(long, default_value_t = 60)]
    rate: u32,

    /// Stop after this many seconds. Ignored when --forever is set.
    #[arg(long, default_value_t = 30)]
    duration: u64,

    /// Send frames forever (Ctrl-C to stop).
    #[arg(long, default_value_t = false)]
    forever: bool,

    /// Quiet — don't print per-second progress.
    #[arg(long, default_value_t = false)]
    quiet: bool,
}

fn synth_frame(frame_index: u64, frame_rate: u32) -> AvatarFrame {
    let t = frame_index as f32 / frame_rate as f32;

    let mut w = BlendshapeWeights::zero();

    // 1 Hz mouth open
    let jaw = ((t * std::f32::consts::TAU).sin() * 0.5 + 0.5) * 0.8;
    w.set(ArkitBlendshape::JawOpen, jaw);

    // 0.3 Hz subtle smile
    let smile = ((t * std::f32::consts::TAU * 0.3).sin() * 0.5 + 0.5) * 0.4;
    w.set(ArkitBlendshape::MouthSmileLeft, smile);
    w.set(ArkitBlendshape::MouthSmileRight, smile);

    // Eye blink: 200 ms closure every 4 s
    let cycle = t.rem_euclid(4.0);
    let blink = if cycle < 0.2 { 1.0 } else { 0.0 };
    w.set(ArkitBlendshape::EyeBlinkLeft, blink);
    w.set(ArkitBlendshape::EyeBlinkRight, blink);

    AvatarFrame {
        timecode: SmpteTimecode::from_frame_index(frame_index, frame_rate as u8),
        audio: atomr_agents_avatar_core::AudioChunk::empty_voice(),
        weights: w,
        emotion: None,
        body: None,
    }
}

#[tokio::main]
async fn main() -> Result<(), Box<dyn std::error::Error>> {
    tracing_subscriber::fmt()
        .with_env_filter(
            tracing_subscriber::EnvFilter::try_from_default_env()
                .unwrap_or_else(|_| tracing_subscriber::EnvFilter::new("info")),
        )
        .init();

    let args = Args::parse();

    let cfg = LiveLinkConfig {
        addr: args.target,
        bind: None,
        max_fps: args.rate,
        label: "smoke-sender".to_string(),
    };
    let sink = LiveLinkSink::new(cfg);
    let (tx, rx) = mpsc::channel::<AvatarFrame>(64);
    let handle = sink.start(rx).await?;

    let frame_period = Duration::from_secs_f64(1.0 / args.rate as f64);
    let mut interval = tokio::time::interval(frame_period);
    interval.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);

    let started = Instant::now();
    let mut frame_index: u64 = 0;
    let mut last_log = Instant::now();

    println!(
        "smoke-sender → {} @ {} Hz ({}); subject 'AtomrAvatar' should appear green in UE Live Link.",
        args.target,
        args.rate,
        if args.forever {
            "forever".to_string()
        } else {
            format!("{}s", args.duration)
        }
    );

    loop {
        interval.tick().await;

        if !args.forever && started.elapsed().as_secs() >= args.duration {
            break;
        }

        let frame = synth_frame(frame_index, args.rate);
        if tx.send(frame).await.is_err() {
            eprintln!("sink channel closed — exiting");
            break;
        }
        frame_index += 1;

        if !args.quiet && last_log.elapsed() >= Duration::from_secs(1) {
            println!(
                "  sent {:>6} frames ({:.1} fps)",
                frame_index,
                frame_index as f64 / started.elapsed().as_secs_f64()
            );
            last_log = Instant::now();
        }
    }

    drop(tx);
    handle.signal_stop();
    let _ = handle.join.await;

    println!(
        "done: {} frames in {:.2}s",
        frame_index,
        started.elapsed().as_secs_f64()
    );
    Ok(())
}
