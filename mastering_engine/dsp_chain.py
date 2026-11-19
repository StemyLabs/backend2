"""
dsp_chain.py – Server-side mastering DSP using pedalboard + pyloudnorm.

Streaming / disk-backed pipeline for low RAM (Render 2 GB):
  Pass 1: chunked EQ → saturation → widen → pre_lufs.wav
  LUFS measure via memmap (BS.1770 integrated)
  Pass 2: chunked gain → limiter → ceiling → 24-bit PCM WAV
"""

from __future__ import annotations

import gc
import io
import json
import logging
import os
import struct
import subprocess
import time
import warnings
from pathlib import Path

import numpy as np
import soundfile as sf
import pyloudnorm as pyln
import scipy.signal

warnings.filterwarnings("ignore", category=UserWarning, module="pedalboard")

try:
    from pedalboard import (
        Pedalboard,
        HighpassFilter,
        LowShelfFilter,
        PeakFilter,
        HighShelfFilter,
        Compressor,
        Limiter,
        Resample,
    )
    PEDALBOARD_AVAILABLE = True
except ImportError as e:
    PEDALBOARD_AVAILABLE = False
    _PEDALBOARD_ERROR = str(e)

from genres import get_preset, DEFAULT_GENRE
from io_stream import (
    CHUNK_SECONDS,
    TARGET_SR as IO_TARGET_SR,
    check_disk_space,
    channels_first_to_samples,
    ensure_temp_dir,
    iter_pedalboard_chunks,
    iter_soundfile_chunks,
    mmap_stereo_wav,
    normalize_to_stereo_channels_first,
    open_pedalboard_input,
    open_pre_lufs_writer,
    probe_audio_path,
    safe_unlink,
    samples_to_channels_first,
    temp_path,
    write_bytes_to_temp,
)

log = logging.getLogger(__name__)

TARGET_SR = IO_TARGET_SR
TARGET_BITS = 24
TARGET_LUFS = -14.0
TARGET_TP_DB = -1.0
MAX_GAIN_DB = 30.0

MAX_UPLOAD_BYTES = int(
    os.environ.get("STEMY_MAX_UPLOAD_BYTES", str(100 * 1024 * 1024))
)


# ─────────────────────────── helpers ────────────────────────────────────────

def _guess_image_mime(data: bytes) -> str:
    if len(data) < 4:
        return "image/jpeg"
    if data[:4] == b"\x89PNG":
        return "image/png"
    return "image/jpeg"


def _db_to_lin(db: float) -> float:
    return 10.0 ** (db / 20.0)


def _lin_to_db(lin: float) -> float:
    if lin <= 0:
        return -120.0
    return 20.0 * np.log10(lin)


def _probe_audio(input_bytes: bytes) -> tuple[float, int, int]:
    with io.BytesIO(input_bytes) as buf:
        with sf.SoundFile(buf) as f:
            frames = len(f)
            sr = int(f.samplerate)
            ch = int(f.channels)
    if sr <= 0 or frames <= 0:
        raise ValueError("Could not read audio length from file.")
    return frames / sr, sr, ch


def _check_upload_size(size_bytes: int) -> None:
    file_mb = size_bytes / (1024 * 1024)
    max_mb = MAX_UPLOAD_BYTES / (1024 * 1024)
    if size_bytes > MAX_UPLOAD_BYTES:
        raise ValueError(
            f"File is {file_mb:.1f} MB; maximum upload size is {max_mb:.0f} MB."
        )


def _ensure_stereo(audio: np.ndarray) -> np.ndarray:
    if audio.ndim == 1:
        audio = np.stack([audio, audio], axis=-1)
    elif audio.shape[1] == 1:
        audio = np.concatenate([audio, audio], axis=-1)
    elif audio.shape[1] > 2:
        audio = audio[:, :2]
    return audio.astype(np.float32)


def _build_eq_board(preset: dict) -> tuple[Pedalboard, dict]:
    comp_cfg = preset["comp"]
    board = Pedalboard([
        HighpassFilter(cutoff_frequency_hz=preset["hpf_hz"]),
        LowShelfFilter(
            cutoff_frequency_hz=preset["low_shelf"]["freq_hz"],
            gain_db=preset["low_shelf"]["gain_db"],
        ),
        PeakFilter(
            cutoff_frequency_hz=preset["mid_dip"]["freq_hz"],
            gain_db=preset["mid_dip"]["gain_db"],
            q=preset["mid_dip"]["q"],
        ),
        PeakFilter(
            cutoff_frequency_hz=preset["presence"]["freq_hz"],
            gain_db=preset["presence"]["gain_db"],
            q=preset["presence"]["q"],
        ),
        HighShelfFilter(
            cutoff_frequency_hz=preset["air_shelf"]["freq_hz"],
            gain_db=preset["air_shelf"]["gain_db"],
        ),
        Compressor(
            threshold_db=comp_cfg["threshold_db"],
            ratio=comp_cfg["ratio"],
            attack_ms=comp_cfg["attack_ms"],
            release_ms=comp_cfg["release_ms"],
        ),
    ])
    return board, comp_cfg


def _process_board_chunk(
    board: Pedalboard,
    chunk_cf: np.ndarray,
    sr: int,
    *,
    reset: bool,
) -> np.ndarray:
    chunk_cf = normalize_to_stereo_channels_first(chunk_cf)
    out = board.process(chunk_cf, sample_rate=sr, reset=reset)
    return np.asarray(out, dtype=np.float32)


def _flush_board(board: Pedalboard, sr: int) -> np.ndarray | None:
    """Drain plugin tails after chunked processing."""
    try:
        tail = board.process(
            np.zeros((2, 1), dtype=np.float32),
            sample_rate=sr,
            reset=True,
        )
        if tail is not None and np.asarray(tail).size > 0:
            return np.asarray(tail, dtype=np.float32)
    except Exception:
        pass
    return None


def _normalize_input_to_44k(input_path: Path) -> Path:
    """Fallback: chunked soundfile read + resample to 44.1 kHz stereo float WAV."""
    out = temp_path("_norm.wav")
    _, src_sr, _ = probe_audio_path(input_path)
    resample_board = Pedalboard([Resample(target_sample_rate=TARGET_SR)])
    block = max(1, CHUNK_SECONDS * src_sr)
    with sf.SoundFile(str(input_path)) as inf:
        with open_pre_lufs_writer(out) as outf:
            while inf.tell() < inf.frames:
                data = inf.read(block, dtype="float32", always_2d=True)
                if data is None or len(data) == 0:
                    break
                data = _ensure_stereo(data)
                if src_sr != TARGET_SR:
                    data = _process_board_chunk(
                        resample_board, data.T, src_sr, reset=False
                    ).T
                outf.write(data)
    return out


def _pass1_stream(
    input_path: Path,
    pre_lufs_path: Path,
    preset: dict,
) -> float:
    """Stream input → pre_lufs float32 WAV. Returns input duration in seconds."""
    board, comp_cfg = _build_eq_board(preset)
    makeup = _db_to_lin(comp_cfg.get("makeup_db", 0.0))
    sat_drive = preset["saturation_drive"]
    width = preset.get("width", 1.0)

    normalized_path: Path | None = None
    try:
        audio_in = None
        try:
            audio_in, sr = open_pedalboard_input(input_path)
            chunk_iter = iter_pedalboard_chunks(audio_in, sr)
            input_dur = audio_in.frames / sr
            log.info("Input via AudioFile @ %d Hz, %.2f s", sr, input_dur)
        except Exception as exc:
            log.warning("AudioFile open failed (%s), using soundfile fallback", exc)
            normalized_path = _normalize_input_to_44k(input_path)
            sr = TARGET_SR
            _, _, _ = probe_audio_path(normalized_path)
            with sf.SoundFile(str(normalized_path)) as nf:
                input_dur = len(nf) / sr
            chunk_iter = (
                samples_to_channels_first(_ensure_stereo(c))
                for c in iter_soundfile_chunks(normalized_path, sr)
            )

        with open_pre_lufs_writer(pre_lufs_path) as writer:
            first = True
            for chunk_cf in chunk_iter:
                chunk_cf = normalize_to_stereo_channels_first(chunk_cf)
                effected = _process_board_chunk(
                    board, chunk_cf, sr, reset=first
                )
                first = False
                effected *= makeup
                samples = channels_first_to_samples(effected)
                samples = _soft_clip_saturation(samples, sat_drive)
                samples = _ms_widen(samples, width)
                writer.write(samples)

            tail = _flush_board(board, sr)
            if tail is not None and tail.size > 0:
                tail = normalize_to_stereo_channels_first(tail) * makeup
                samples = _ms_widen(
                    _soft_clip_saturation(channels_first_to_samples(tail), sat_drive),
                    width,
                )
                writer.write(samples)

        return input_dur
    finally:
        if audio_in is not None:
            try:
                audio_in.close()
            except Exception:
                pass
        safe_unlink(normalized_path)


def _measure_file_true_peak(wav_path: Path, sr: int = TARGET_SR) -> float:
    """Measure true peak (inter-sample peak) with 4x polyphase resampling."""
    try:
        peak = 0.0
        with sf.SoundFile(str(wav_path)) as f:
            block = sr * 10
            while f.tell() < f.frames:
                data = f.read(block, dtype="float32", always_2d=True)
                if data is None or len(data) == 0:
                    break
                os_data = scipy.signal.resample_poly(data, 4, 1, axis=0)
                peak = max(peak, float(np.max(np.abs(os_data))))
        return _lin_to_db(peak) if peak > 1e-6 else -120.0
    except Exception as exc:
        log.warning("True peak measurement failed: %s", exc)
        return -1.0


def _scale_wav_pcm24_in_place(wav_path: Path, scale: float) -> None:
    data, sr = sf.read(str(wav_path), dtype="float32", always_2d=True)
    data = data * scale
    sf.write(str(wav_path), data, sr, format="WAV", subtype="PCM_24")


def _pass2_stream(
    pre_lufs_path: Path,
    output_path: Path,
    preset: dict,
    *,
    measured_lufs: float,
    gain_needed: float,
    target_tp_db: float,
) -> tuple[float, float, float, float]:
    """Apply LUFS gain, limiter, ceiling; write PCM_24 WAV. Return (lufs, tp, dr, duration)."""
    limiter = Pedalboard([
        Limiter(
            threshold_db=preset["limiter"]["threshold_db"],
            release_ms=preset["limiter"]["release_ms"],
        )
    ])
    gain_lin = _db_to_lin(gain_needed)
    hard_ceil = _db_to_lin(target_tp_db - 0.05)

    sample_count = 0
    peak_max = 0.0
    rms_sum = 0.0
    first = True

    with sf.SoundFile(
        str(output_path),
        mode="w",
        samplerate=TARGET_SR,
        channels=2,
        format="WAV",
        subtype="PCM_24",
    ) as pcm_writer:
        for chunk in iter_soundfile_chunks(pre_lufs_path, TARGET_SR):
            chunk = chunk * gain_lin
            chunk_cf = samples_to_channels_first(chunk)
            chunk_cf = _process_board_chunk(
                limiter, chunk_cf, TARGET_SR, reset=first
            )
            first = False
            chunk = channels_first_to_samples(chunk_cf)

            peak = float(np.max(np.abs(chunk)))
            peak_max = max(peak_max, peak)
            if peak > hard_ceil:
                chunk = chunk * (hard_ceil / peak)
                peak_max = min(peak_max, hard_ceil)

            rms_sum += float(np.mean(chunk ** 2)) * len(chunk)
            sample_count += len(chunk)
            pcm_writer.write(chunk)

        tail = _flush_board(limiter, TARGET_SR)
        if tail is not None and tail.size > 0:
            chunk = channels_first_to_samples(tail)
            peak = float(np.max(np.abs(chunk)))
            peak_max = max(peak_max, peak)
            if peak > hard_ceil:
                chunk = chunk * (hard_ceil / peak)
            rms_sum += float(np.mean(chunk ** 2)) * len(chunk)
            sample_count += len(chunk)
            pcm_writer.write(chunk)

    duration = sample_count / TARGET_SR if TARGET_SR else 0.0

    # True Peak (ITU-R BS.1770 4x oversampling) safety verification
    actual_tp = _measure_file_true_peak(output_path, TARGET_SR)
    if actual_tp > target_tp_db:
        safety_scale = _db_to_lin(target_tp_db - 0.05) / _db_to_lin(actual_tp)
        log.info(
            "Python DSP True-Peak safety applied: %.2f dBTP exceeds target %.2f dBTP -> scaled by %.4f",
            actual_tp,
            target_tp_db,
            safety_scale,
        )
        _scale_wav_pcm24_in_place(output_path, safety_scale)
        actual_tp = target_tp_db - 0.05

    final_tp = actual_tp
    rms = (rms_sum / max(sample_count, 1)) ** 0.5
    rms_db = 20 * np.log10(rms) if rms > 1e-6 else -120.0
    final_dr = max(0.0, final_tp - rms_db)
    if np.isfinite(measured_lufs) and measured_lufs > -70:
        final_lufs = float(np.clip(measured_lufs + gain_needed, -70.0, 0.0))
    else:
        final_lufs = -14.0

    return final_lufs, final_tp, final_dr, duration


# ─────────────────────────── metadata embedding ─────────────────────────────

_METADATA_SKIP_KEYS = frozenset({"artworkUrl", "progress", "progressLabel"})


def _clean_metadata(metadata: dict | None) -> dict | None:
    """Drop internal/job fields and empty values before embedding."""
    if not metadata:
        return None
    cleaned = {
        k: v
        for k, v in metadata.items()
        if k not in _METADATA_SKIP_KEYS and v is not None and str(v).strip()
    }
    return cleaned or None


def _embed_riff_metadata(
    wav_bytes: bytes,
    metadata: dict | None = None,
    artwork_bytes: bytes | None = None,
) -> bytes:
    if (not metadata and not artwork_bytes) or len(wav_bytes) < 12:
        return wav_bytes
    if wav_bytes[:4] != b"RIFF" or wav_bytes[8:12] != b"WAVE":
        return wav_bytes
    try:
        info_payload = b""
        if metadata:
            copyright_val = metadata.get("copyright")
            if not copyright_val and metadata.get("copyrightYear"):
                copyright_val = f"℗ {metadata.get('copyrightYear')}"

            comment_parts = []
            if metadata.get("comment"):
                comment_parts.append(str(metadata.get("comment")))
            if metadata.get("upc"):
                comment_parts.append(f"UPC:{metadata.get('upc')}")
            if metadata.get("explicit"):
                comment_parts.append(f"Content:{metadata.get('explicit')}")
            if metadata.get("bpm"):
                comment_parts.append(f"BPM:{metadata.get('bpm')}")
            if metadata.get("key"):
                comment_parts.append(f"Key:{metadata.get('key')}")
            if metadata.get("label"):
                comment_parts.append(f"Label:{metadata.get('label')}")

            chunk_map = {
                "INAM": metadata.get("title"),
                "IART": metadata.get("artist"),
                "IPRD": metadata.get("album"),
                "ICRD": metadata.get("year"),
                "IGNR": metadata.get("genre"),
                "ICOP": copyright_val,
                "ISRC": metadata.get("isrc"),
                "ITRK": metadata.get("track"),
                "ICMW": metadata.get("composer"),
                "ICMT": " | ".join(comment_parts) if comment_parts else None,
                "IPUB": metadata.get("publisher") or metadata.get("label"),
            }
            for ck_id, val in chunk_map.items():
                val_str = str(val).strip() if val else ""
                if not val_str:
                    continue
                raw = val_str.encode("utf-8") + b"\x00"
                if len(raw) % 2:
                    raw += b"\x00"
                info_payload += ck_id.encode() + struct.pack("<I", len(raw)) + raw

        chunks_to_insert = []
        if info_payload:
            list_body = b"INFO" + info_payload
            if len(list_body) % 2:
                list_body += b"\x00"
            chunks_to_insert.append(
                b"LIST" + struct.pack("<I", len(list_body)) + list_body
            )
        if not chunks_to_insert:
            return wav_bytes

        pos = 12
        out = bytearray(wav_bytes[:12])
        while pos + 8 <= len(wav_bytes):
            ck_id = wav_bytes[pos : pos + 4]
            ck_sz = struct.unpack("<I", wav_bytes[pos + 4 : pos + 8])[0]
            ck_end = pos + 8 + ck_sz
            if ck_sz % 2:
                ck_end += 1
            if ck_id == b"data":
                for chunk_bytes in chunks_to_insert:
                    out.extend(chunk_bytes)
            out.extend(wav_bytes[pos:ck_end])
            pos = ck_end
        riff_size = len(out) - 8
        out[4:8] = struct.pack("<I", riff_size)
        return bytes(out)
    except Exception as exc:
        log.warning("Failed to embed RIFF metadata: %s", exc)
        return wav_bytes


def _embed_id3_metadata_file(
    wav_path: Path,
    metadata: dict | None = None,
    artwork_bytes: bytes | None = None,
) -> None:
    """Embed ID3v2 tags (incl. APIC cover art) — widely supported by media players."""
    meta = _clean_metadata(metadata)
    if not meta and not artwork_bytes:
        return
    try:
        from mutagen.wave import WAVE
        from mutagen.id3 import (
            APIC,
            COMM,
            TALB,
            TBPM,
            TCOP,
            TCOM,
            TCON,
            TDRC,
            TIT2,
            TKEY,
            TPE1,
            TPUB,
            TRCK,
            TSRC,
            TXXX,
        )
    except ImportError:
        log.error(
            "mutagen not installed — run: pip install mutagen  (artwork will be missing)"
        )
        return

    frame_map = (
        ("title", TIT2),
        ("artist", TPE1),
        ("album", TALB),
        ("year", TDRC),
        ("track", TRCK),
        ("genre", TCON),
        ("copyright", TCOP),
        ("composer", TCOM),
        ("isrc", TSRC),
        ("publisher", TPUB),
        ("bpm", TBPM),
        ("key", TKEY),
    )

    try:
        audio = WAVE(wav_path)
        if audio.tags is None:
            audio.add_tags()

        if meta:
            # Normalize copyright from copyrightYear when needed
            if not meta.get("copyright") and meta.get("copyrightYear"):
                meta = {**meta, "copyright": f"℗ {meta.get('copyrightYear')}"}
            if not meta.get("publisher") and meta.get("label"):
                meta = {**meta, "publisher": meta.get("label")}

            for key, frame_cls in frame_map:
                val = meta.get(key)
                if not val:
                    continue
                frame_id = frame_cls.__name__
                audio.tags.delall(frame_id)
                audio.tags.add(frame_cls(encoding=3, text=str(val)))
            comment_parts = []
            if meta.get("comment"):
                comment_parts.append(str(meta.get("comment")))
            if meta.get("upc"):
                comment_parts.append(f"UPC:{meta.get('upc')}")
            if meta.get("explicit"):
                comment_parts.append(f"Content:{meta.get('explicit')}")
            if meta.get("label") and meta.get("publisher") != meta.get("label"):
                comment_parts.append(f"Label:{meta.get('label')}")
            if comment_parts:
                audio.tags.delall("COMM")
                audio.tags.add(
                    COMM(
                        encoding=3,
                        lang="eng",
                        desc="",
                        text=" | ".join(comment_parts),
                    )
                )
            if meta.get("upc"):
                # Replace existing UPC user text only; leave other TXXX frames alone
                for frame in list(audio.tags.getall("TXXX")):
                    if getattr(frame, "desc", "") == "UPC":
                        audio.tags.discard(frame)
                audio.tags.add(
                    TXXX(encoding=3, desc="UPC", text=str(meta.get("upc")))
                )

        if artwork_bytes:
            mime = _guess_image_mime(artwork_bytes)
            audio.tags.delall("APIC")
            audio.tags.add(
                APIC(
                    encoding=3,
                    mime=mime,
                    type=3,
                    desc="Cover",
                    data=artwork_bytes,
                )
            )
            log.info(
                "Embedded ID3 cover art (%d bytes, %s)",
                len(artwork_bytes),
                mime,
            )

        audio.save()
        if artwork_bytes:
            log.info("ID3 metadata saved to %s (includes cover art)", wav_path.name)
        else:
            log.info("ID3 metadata saved to %s", wav_path.name)
    except Exception as exc:
        log.error("Failed to embed ID3 metadata: %s", exc, exc_info=True)


def _embed_riff_metadata_file(
    wav_path: Path,
    metadata: dict | None = None,
    artwork_bytes: bytes | None = None,
) -> None:
    """Embed RIFF INFO + ID3 tags into the mastered WAV."""
    meta = _clean_metadata(metadata)
    if not meta and not artwork_bytes:
        return
    max_embed = int(os.environ.get("STEMY_METADATA_MAX_BYTES", str(200 * 1024 * 1024)))
    size = wav_path.stat().st_size
    if size > max_embed:
        log.warning(
            "Skipping metadata embed for %.1f MB output (limit %.1f MB)",
            size / 1e6,
            max_embed / 1e6,
        )
        return

    if meta:
        data = wav_path.read_bytes()
        embedded = _embed_riff_metadata(data, meta, None)
        if embedded is not data:
            wav_path.write_bytes(embedded)
        del data

    _embed_id3_metadata_file(wav_path, meta, artwork_bytes)


def _true_peak_db(audio: np.ndarray) -> float:
    peak = float(np.max(np.abs(audio)))
    if peak < 0.001:
        return -120.0
    if audio.ndim == 1:
        return _lin_to_db(peak)
    interp = np.max(np.abs(0.5 * (audio[:-1] + audio[1:])))
    return _lin_to_db(max(peak, float(np.max(np.abs(interp)))))


def _lufs(audio: np.ndarray, sr: int) -> float:
    meter = pyln.Meter(sr)
    if isinstance(audio, np.memmap):
        return meter.integrated_loudness(audio)
    return meter.integrated_loudness(np.asarray(audio, dtype=np.float64))


def _dynamic_range(audio: np.ndarray) -> float:
    rms = np.sqrt(np.mean(audio ** 2))
    if rms < 1e-6:
        return 0.0
    rms_db = 20 * np.log10(rms)
    peak_db = _true_peak_db(audio)
    return max(0, peak_db - rms_db)


def _ms_widen(audio: np.ndarray, width: float) -> np.ndarray:
    if width <= 0 or abs(width - 1.0) < 1e-3:
        return audio
    L = audio[:, 0]
    R = audio[:, 1]
    mid = (L + R) * 0.5
    side = (L - R) * 0.5
    side_scaled = side * width
    L_out = mid + side_scaled
    R_out = mid - side_scaled
    out = np.stack([L_out, R_out], axis=-1)
    rms_in = float(np.sqrt(np.mean(audio ** 2))) + 1e-9
    rms_out = float(np.sqrt(np.mean(out ** 2))) + 1e-9
    return (out * (rms_in / rms_out)).astype(np.float32)


def _soft_clip_saturation(audio: np.ndarray, drive: float) -> np.ndarray:
    k = float(np.clip(drive, 0.0, 1.5))
    if k < 1e-4:
        return audio
    pre = audio * (1.0 + k * 0.5)
    shaped = pre - (k / 3.0) * pre ** 3
    normaliser = float(np.tanh(1.1))
    out = np.tanh(shaped * 1.1) / normaliser
    rms_in = float(np.sqrt(np.mean(audio ** 2))) + 1e-9
    rms_out = float(np.sqrt(np.mean(out ** 2))) + 1e-9
    return (out * (rms_in / rms_out)).astype(np.float32)


def _get_stemy_master_bin() -> Path | None:
    env_bin = os.environ.get("STEMY_MASTER_BIN")
    if env_bin and Path(env_bin).exists():
        return Path(env_bin)

    base = Path(__file__).resolve().parent.parent / "hiphop" / "build" / "tools" / "stemy_master"
    candidates = [
        base / "Release" / "stemy_master.exe",
        base / "Debug" / "stemy_master.exe",
        base / "stemy_master.exe",
        base / "stemy_master",
    ]
    for c in candidates:
        if c.exists():
            return c
    return None


def _get_stemy_export_bin() -> Path | None:
    env_bin = os.environ.get("STEMY_EXPORT_BIN")
    if env_bin and Path(env_bin).exists():
        return Path(env_bin)

    base = Path(__file__).resolve().parent.parent / "hiphop" / "build" / "tools" / "stemy_export_review"
    candidates = [
        base / "Release" / "stemy_export_review.exe",
        base / "Debug" / "stemy_export_review.exe",
        base / "stemy_export_review.exe",
        base / "stemy_export_review",
    ]
    for c in candidates:
        if c.exists():
            return c
    return None


def _get_boombap_bin() -> Path | None:
    env_bin = os.environ.get("STEMY_BOOMBAP_BIN")
    if env_bin and Path(env_bin).exists():
        return Path(env_bin)

    base = Path(__file__).resolve().parent.parent / "boombap" / "build"
    candidates = [
        base / "MasteringService_artefacts" / "Release" / "MasteringService.exe",
        base / "MasteringService_artefacts" / "Release" / "MasteringService",
        base / "MasteringService_artefacts" / "Debug" / "MasteringService.exe",
        base / "MasteringService_artefacts" / "Debug" / "MasteringService",
        base / "Release" / "MasteringService.exe",
        base / "Debug" / "MasteringService.exe",
        base / "MasteringService.exe",
        base / "MasteringService",
    ]
    for c in candidates:
        if c.exists():
            return c
    return None


def _get_trap_master_bin() -> Path | None:
    """Locate Ahmad's stemy_trap_master binary (Trap Phase 3C C1)."""
    env_bin = os.environ.get("STEMY_TRAP_BIN")
    if env_bin and Path(env_bin).exists():
        return Path(env_bin)

    base = Path(__file__).resolve().parent.parent / "trap" / "build" / "tools" / "stemy_trap_master"
    candidates = [
        base / "Release" / "stemy_trap_master.exe",
        base / "Debug" / "stemy_trap_master.exe",
        base / "stemy_trap_master.exe",
        base / "stemy_trap_master",
    ]
    for c in candidates:
        if c.exists():
            return c
    return None


def _get_trap_c1_config() -> Path | None:
    """Locate the approved Trap C1 config (C1_floor-0.5.json / final_approved_C1_floor-0.5.json)."""
    env_cfg = os.environ.get("STEMY_TRAP_CONFIG")
    if env_cfg and Path(env_cfg).exists():
        return Path(env_cfg)

    base = Path(__file__).resolve().parent.parent / "trap" / "config" / "trap"
    for name in ("final_approved_C1_floor-0.5.json", "C1_floor-0.5.json"):
        cfg = base / name
        if cfg.exists():
            return cfg
    return None


def _export_pcm24_soundfile(src_path: Path, dst_path: Path) -> None:
    data, sr = sf.read(str(src_path), dtype="float32", always_2d=True)
    sf.write(str(dst_path), data, sr, format="WAV", subtype="PCM_24")


def _ensure_cpp_compliant_input(input_path: Path) -> tuple[Path, bool]:
    """
    stemy_master.exe requires a stereo RIFF WAV at 44.1k, 48k, 88.2k, or 96k.
    If the uploaded file is MP3, FLAC, AIFF, mono, or non-compliant sample rate,
    decode and render it to a temporary compliant stereo float WAV.
    Returns (path_to_use, is_temporary).
    """
    input_path = Path(input_path)
    is_compliant = False
    try:
        with sf.SoundFile(str(input_path)) as f:
            if (
                f.format == "WAV"
                and f.channels == 2
                and f.samplerate in (44100, 48000, 88200, 96000)
            ):
                is_compliant = True
    except Exception:
        is_compliant = False

    if is_compliant:
        return input_path, False

    log.info("Pre-conditioning input audio (%s) to compliant stereo WAV for C++ engine...", input_path.suffix)
    out_wav = temp_path("_cpp_preconditioned.wav")

    # Try pedalboard.io.AudioFile first (handles mp3, wav, flac, ogg, etc.)
    try:
        from pedalboard.io import AudioFile
        with AudioFile(str(input_path)) as af:
            sr = int(af.samplerate)
            if sr not in (44100, 48000, 88200, 96000):
                sr = 44100
                resampled = af.resampled_to(sr)
            else:
                resampled = af

            with sf.SoundFile(
                str(out_wav),
                mode="w",
                samplerate=sr,
                channels=2,
                format="WAV",
                subtype="FLOAT",
            ) as writer:
                block_size = sr * 30
                while resampled.tell() < resampled.frames:
                    chunk = resampled.read(block_size)
                    if chunk is None or chunk.size == 0:
                        break
                    if chunk.ndim == 1:
                        stereo = np.column_stack([chunk, chunk])
                    elif chunk.shape[0] == 1:
                        stereo = np.column_stack([chunk[0], chunk[0]])
                    elif chunk.shape[0] >= 2:
                        stereo = chunk[:2].T
                    else:
                        stereo = chunk.T
                    writer.write(stereo.astype(np.float32))
        return out_wav, True
    except Exception as exc:
        log.warning("AudioFile pre-conditioning failed (%s), attempting ffmpeg fallback...", exc)
        safe_unlink(out_wav)

    # Fallback to ffmpeg
    try:
        cmd = [
            "ffmpeg",
            "-y",
            "-i", str(input_path),
            "-ac", "2",
            "-ar", "44100",
            "-c:a", "pcm_f32le",
            str(out_wav)
        ]
        res = subprocess.run(cmd, capture_output=True, text=True)
        if res.returncode == 0 and out_wav.exists() and out_wav.stat().st_size > 44:
            return out_wav, True
    except Exception as exc2:
        log.error("ffmpeg pre-conditioning failed: %s", exc2)
        safe_unlink(out_wav)

    return input_path, False


def _get_hiphop_v2_config() -> Path | None:
    env_cfg = os.environ.get("STEMY_HIPHOP_CONFIG")
    if env_cfg and Path(env_cfg).exists():
        return Path(env_cfg)

    cfg = Path(__file__).resolve().parent.parent / "hiphop" / "config" / "hiphop" / "final_v2.json"
    if cfg.exists():
        return cfg
    return None


def master_hiphop_cpp(
    input_path: Path | str,
    output_path: Path | str,
    *,
    metadata: dict | None = None,
    artwork_bytes: bytes | None = None,
) -> dict:
    exe = _get_stemy_master_bin()
    cfg = _get_hiphop_v2_config()
    exp_exe = _get_stemy_export_bin()

    if not exe or not cfg:
        raise RuntimeError("STEMY Hip-Hop C++ engine or final_v2.json configuration is missing.")

    input_path = Path(input_path)
    output_path = Path(output_path)
    preconditioned_path, is_tmp_input = _ensure_cpp_compliant_input(input_path)

    float_output_path = temp_path("_cpp_float.wav")
    report_json_path = temp_path("_report.json")

    cmd = [
        str(exe),
        str(preconditioned_path),
        str(float_output_path),
        "--config",
        str(cfg),
        "--report-json",
        str(report_json_path),
        "--quiet",
    ]

    log.info("Executing STEMY Hip-Hop C++ engine: %s", " ".join(cmd))
    t0 = time.perf_counter()
    res = subprocess.run(cmd, capture_output=True, text=True)

    try:
        if res.returncode != 0:
            log.error("STEMY Hip-Hop C++ engine error (exit code %d): %s", res.returncode, res.stderr or res.stdout)
            raise RuntimeError(f"C++ mastering engine failed: {res.stderr or res.stdout}")

        if not report_json_path.exists():
            raise RuntimeError("STEMY Hip-Hop C++ engine completed without writing report JSON.")

        with open(report_json_path, "r", encoding="utf-8") as f:
            report = json.load(f)

        out_analysis = report.get("output_analysis", {})
        final_lufs = out_analysis.get("integrated_lufs", TARGET_LUFS)
        final_tp = out_analysis.get("true_peak_dbtp", TARGET_TP_DB)
        final_dr = out_analysis.get("crest_factor_db", 0.0)
        duration = out_analysis.get("duration_seconds", 0.0)

        # Export 32-bit float master WAV to official 24-bit PCM WAV with TPDF dither
        if exp_exe and exp_exe.exists():
            log.info("Exporting to 24-bit PCM WAV via stemy_export_review...")
            exp_res = subprocess.run([str(exp_exe), str(float_output_path), str(output_path)], capture_output=True, text=True)
            if exp_res.returncode != 0:
                log.warning("stemy_export_review failed (%s), writing 24-bit PCM via soundfile fallback...", exp_res.stderr or exp_res.stdout)
                _export_pcm24_soundfile(float_output_path, output_path)
        else:
            _export_pcm24_soundfile(float_output_path, output_path)

        if metadata or artwork_bytes:
            _embed_riff_metadata_file(output_path, metadata, artwork_bytes)

        elapsed = time.perf_counter() - t0
        log.info(
            "STEMY Hip-Hop C++ Master complete — %.1fs LUFS=%.1f dBTP=%.2f DR=%.1f (target ceiling: -1.05 dBTP)",
            elapsed,
            final_lufs,
            final_tp,
            final_dr,
        )

        return {
            "lufs": round(float(final_lufs), 1),
            "dbtp": round(float(final_tp), 2),
            "dr": round(float(final_dr), 1),
            "duration": round(float(duration), 2),
            "genre": "hiphop",
            "target_lufs": -9.0,
            "target_tp_db": -1.05,
            "engine": "stemy_hiphop_cpp_v2",
        }
    finally:
        safe_unlink(report_json_path)
        safe_unlink(float_output_path)
        if is_tmp_input:
            safe_unlink(preconditioned_path)


def master_boombap_cpp(
    input_path: Path | str,
    output_path: Path | str,
    *,
    metadata: dict | None = None,
    artwork_bytes: bytes | None = None,
) -> dict:
    exe = _get_boombap_bin()
    if not exe:
        raise RuntimeError("STEMY Boom Bap C++ engine (MasteringService) executable is missing.")

    input_path = Path(input_path)
    output_path = Path(output_path)
    preconditioned_path, is_tmp_input = _ensure_cpp_compliant_input(input_path)

    raw_output_path = temp_path("_boombap_raw.wav")

    cmd = [
        str(exe),
        "-f",
        str(preconditioned_path),
        str(raw_output_path),
    ]

    log.info("Executing STEMY Boom Bap C++ engine: %s", " ".join(cmd))
    t0 = time.perf_counter()
    res = subprocess.run(cmd, capture_output=True, text=True)

    try:
        if res.returncode != 0:
            log.error("STEMY Boom Bap C++ engine error (exit code %d): %s", res.returncode, res.stderr or res.stdout)
            raise RuntimeError(f"Boom Bap C++ mastering engine failed: {res.stderr or res.stdout}")

        if not raw_output_path.exists() or raw_output_path.stat().st_size < 44:
            raise RuntimeError("STEMY Boom Bap C++ engine completed without generating output WAV.")

        # Export to 24-bit PCM WAV
        _export_pcm24_soundfile(raw_output_path, output_path)

        # Measure audio output metrics
        audio, sr = sf.read(str(output_path), dtype="float32", always_2d=True)
        final_lufs = _lufs(audio, sr)
        final_tp = _true_peak_db(audio)
        final_dr = _dynamic_range(audio)
        duration = float(len(audio)) / float(sr)

        if metadata or artwork_bytes:
            _embed_riff_metadata_file(output_path, metadata, artwork_bytes)

        elapsed = time.perf_counter() - t0
        log.info(
            "STEMY Boom Bap C++ Master complete — %.1fs LUFS=%.1f dBTP=%.2f DR=%.1f",
            elapsed,
            final_lufs,
            final_tp,
            final_dr,
        )

        return {
            "lufs": round(float(final_lufs), 1),
            "dbtp": round(float(final_tp), 2),
            "dr": round(float(final_dr), 1),
            "duration": round(float(duration), 2),
            "genre": "boombap",
            "target_lufs": -9.0,
            "target_tp_db": -1.3,
            "engine": "xavier_boombap_juce",
        }
    finally:
        safe_unlink(raw_output_path)
        if is_tmp_input:
            safe_unlink(preconditioned_path)


def master_trap_cpp(
    input_path: Path | str,
    output_path: Path | str,
    *,
    metadata: dict | None = None,
    artwork_bytes: bytes | None = None,
) -> dict:
    """
    Master using Ahmad's Trap C++ engine (Phase 3C C1 — stemy_trap_master).
    Engine performs automatic gain/clip search; output LUFS varies per track.
    Approved config: C1_floor-0.5.json (trap-p3c-C1).
    """
    exe = _get_trap_master_bin()
    cfg = _get_trap_c1_config()
    exp_exe = _get_stemy_export_bin()

    if not exe:
        raise RuntimeError(
            "STEMY Trap C++ engine (stemy_trap_master) executable is missing. "
            "Build it on the server: cd trap/build && cmake --build . --target stemy_trap_master"
        )
    if not cfg:
        raise RuntimeError(
            "STEMY Trap approved config (C1_floor-0.5.json) is missing at trap/config/trap/."
        )

    input_path = Path(input_path)
    output_path = Path(output_path)
    preconditioned_path, is_tmp_input = _ensure_cpp_compliant_input(input_path)

    float_output_path = temp_path("_trap_float.wav")
    report_json_path = temp_path("_trap_report.json")

    cmd = [
        str(exe),
        str(preconditioned_path),
        str(float_output_path),
        "--config",
        str(cfg),
        "--report-json",
        str(report_json_path),
    ]

    log.info("Executing STEMY Trap C++ engine (trap-p3c-C1): %s", " ".join(str(x) for x in cmd))
    t0 = time.perf_counter()
    res = subprocess.run(cmd, capture_output=True, text=True)

    try:
        if res.returncode != 0:
            log.error(
                "STEMY Trap C++ engine error (exit code %d): %s",
                res.returncode,
                res.stderr or res.stdout,
            )
            raise RuntimeError(f"Trap C++ mastering engine failed: {res.stderr or res.stdout}")

        if not float_output_path.exists() or float_output_path.stat().st_size < 44:
            raise RuntimeError("STEMY Trap C++ engine completed without generating output WAV.")

        # Read report for output metrics if available
        final_lufs = None
        final_tp = None

        if report_json_path.exists():
            try:
                with open(report_json_path, "r", encoding="utf-8") as f:
                    report = json.load(f)
                out_metrics = report.get("output_metrics", {})
                if "lufs_i" in out_metrics:
                    final_lufs = float(out_metrics["lufs_i"])
                if "true_peak_dbtp" in out_metrics:
                    final_tp = float(out_metrics["true_peak_dbtp"])
            except Exception as exc:
                log.warning("Could not parse Trap C++ report JSON: %s", exc)

        # Export 32-bit float master WAV to official 24-bit PCM WAV (with TPDF dither if stemy_export_review exists)
        if exp_exe and exp_exe.exists():
            log.info("Exporting to 24-bit PCM WAV via stemy_export_review...")
            exp_res = subprocess.run([str(exp_exe), str(float_output_path), str(output_path)], capture_output=True, text=True)
            if exp_res.returncode != 0:
                log.warning("stemy_export_review failed (%s), writing 24-bit PCM via soundfile fallback...", exp_res.stderr or exp_res.stdout)
                _export_pcm24_soundfile(float_output_path, output_path)
        else:
            _export_pcm24_soundfile(float_output_path, output_path)

        # Measure audio output metrics directly from the final 24-bit file
        audio, sr = sf.read(str(output_path), dtype="float32", always_2d=True)
        measured_lufs = _lufs(audio, sr)
        measured_tp = _true_peak_db(audio)
        final_dr = _dynamic_range(audio)
        duration = float(len(audio)) / float(sr)
        del audio

        # If report didn't provide metrics, use the measured values
        if final_lufs is None:
            final_lufs = measured_lufs
        if final_tp is None:
            final_tp = measured_tp

        if metadata or artwork_bytes:
            _embed_riff_metadata_file(output_path, metadata, artwork_bytes)

        elapsed = time.perf_counter() - t0
        log.info(
            "STEMY Trap C++ Master complete — %.1fs LUFS=%.1f dBTP=%.2f DR=%.1f (trap-p3c-C1, ceiling -1.0 dBTP)",
            elapsed,
            final_lufs,
            final_tp,
            final_dr,
        )

        return {
            "lufs": round(float(final_lufs), 1),
            "dbtp": round(float(final_tp), 2),
            "dr": round(float(final_dr), 1),
            "duration": round(float(duration), 2),
            "genre": "trap",
            "target_tp_db": -1.0,
            "engine": "ahmad_trap_cpp_p3c_c1",
        }
    finally:
        safe_unlink(report_json_path)
        safe_unlink(float_output_path)
        if is_tmp_input:
            safe_unlink(preconditioned_path)


# ─────────────────────────── public API ─────────────────────────────────────

def master_audio_file(
    input_path: Path | str,
    output_path: Path | str,
    genre: str = DEFAULT_GENRE,
    *,
    target_lufs: float = TARGET_LUFS,
    target_tp_db: float = TARGET_TP_DB,
    metadata: dict | None = None,
    artwork_bytes: bytes | None = None,
) -> dict:
    """
    Master from disk paths; writes 24-bit PCM WAV to output_path.
    Returns analysis dict (same keys as master_audio).
    """
    input_path = Path(input_path)
    output_path = Path(output_path)
    ensure_temp_dir()

    if genre and genre.strip().lower() in ("hiphop", "hip-hop", "hip_hop"):
        exe = _get_stemy_master_bin()
        cfg = _get_hiphop_v2_config()
        if exe and cfg:
            log.info("Using STEMY Hip-Hop C++ Engine (v2)...")
            try:
                return master_hiphop_cpp(
                    input_path,
                    output_path,
                    metadata=metadata,
                    artwork_bytes=artwork_bytes,
                )
            except Exception as exc:
                log.warning("C++ Hip-Hop engine failed (%s), falling back to Python DSP...", exc)

    if genre and genre.strip().lower() in ("boombap", "boom-bap", "boom_bap", "boom"):
        exe = _get_boombap_bin()
        if exe:
            log.info("Using STEMY Boom Bap C++ Engine (Xavier JUCE)...")
            try:
                return master_boombap_cpp(
                    input_path,
                    output_path,
                    metadata=metadata,
                    artwork_bytes=artwork_bytes,
                )
            except Exception as exc:
                log.warning("C++ Boom Bap engine failed (%s), falling back to Python DSP...", exc)

    if genre and genre.strip().lower() in ("trap",):
        exe = _get_trap_master_bin()
        cfg = _get_trap_c1_config()
        if exe and cfg:
            log.info("Using STEMY Trap C++ Engine (Ahmad Phase 3C C1)...")
            try:
                return master_trap_cpp(
                    input_path,
                    output_path,
                    metadata=metadata,
                    artwork_bytes=artwork_bytes,
                )
            except Exception as exc:
                log.warning("C++ Trap engine failed (%s), falling back to Python DSP...", exc)

    if not PEDALBOARD_AVAILABLE:
        raise RuntimeError(
            f"pedalboard is not installed: {_PEDALBOARD_ERROR}. "
            "Run: pip install pedalboard"
        )

    t0 = time.perf_counter()
    size_bytes = input_path.stat().st_size
    _check_upload_size(size_bytes)

    duration_sec, src_sr, channels = probe_audio_path(input_path)
    check_disk_space(duration_sec)

    preset = get_preset(genre)
    target_lufs = preset.get("target_lufs", target_lufs)
    target_tp_db = preset.get("target_tp_db", target_tp_db)

    log.info(
        "Mastering — genre=%s target_lufs=%.1f target_tp=%.1f (%.2f s, %d Hz, %d ch, %.1f MB)",
        genre,
        target_lufs,
        target_tp_db,
        duration_sec,
        src_sr,
        channels,
        size_bytes / (1024 * 1024),
    )

    pre_lufs_path = temp_path("_pre.wav")
    try:
        t1 = time.perf_counter()
        input_dur = _pass1_stream(input_path, pre_lufs_path, preset)
        log.info("Pass 1 (DSP): %.1fs", time.perf_counter() - t1)

        gc.collect()

        t2 = time.perf_counter()
        audio_mmap = mmap_stereo_wav(pre_lufs_path, subtype="FLOAT")
        try:
            measured_lufs = _lufs(audio_mmap, TARGET_SR)
        finally:
            del audio_mmap
            gc.collect()
        gain_needed = 0.0
        if np.isfinite(measured_lufs) and measured_lufs > -70:
            gain_needed = float(
                np.clip(target_lufs - measured_lufs, -MAX_GAIN_DB, MAX_GAIN_DB)
            )
        log.info("LUFS measure: %.2f → gain %.2f dB (%.1fs)", measured_lufs, gain_needed, time.perf_counter() - t2)

        t3 = time.perf_counter()
        final_lufs, final_tp, final_dr, duration = _pass2_stream(
            pre_lufs_path,
            output_path,
            preset,
            measured_lufs=measured_lufs,
            gain_needed=gain_needed,
            target_tp_db=target_tp_db,
        )
        log.info("Pass 2 (gain/limit/out): %.1fs", time.perf_counter() - t3)

        if metadata or artwork_bytes:
            _embed_riff_metadata_file(output_path, metadata, artwork_bytes)

        total = time.perf_counter() - t0
        log.info(
            "TOTAL: %.1fs (rtf=%.1fx) LUFS=%.1f dBTP=%.2f DR=%.1f",
            total,
            total / max(input_dur, 0.01),
            final_lufs,
            final_tp,
            final_dr,
        )

        return {
            "lufs": round(final_lufs, 1),
            "dbtp": round(final_tp, 2),
            "dr": round(final_dr, 1),
            "duration": round(duration, 2),
            "genre": genre,
            "target_lufs": target_lufs,
            "target_tp_db": target_tp_db,
        }
    finally:
        safe_unlink(pre_lufs_path)
        gc.collect()


def master_audio(
    input_bytes: bytes,
    genre: str = DEFAULT_GENRE,
    *,
    target_lufs: float = TARGET_LUFS,
    target_tp_db: float = TARGET_TP_DB,
    metadata: dict | None = None,
    artwork_bytes: bytes | None = None,
) -> tuple[bytes, dict]:
    """In-memory wrapper: temp files + master_audio_file."""
    in_path = write_bytes_to_temp(input_bytes, suffix=".audio")
    out_path = temp_path("_out.wav")
    try:
        analysis = master_audio_file(
            in_path,
            out_path,
            genre,
            target_lufs=target_lufs,
            target_tp_db=target_tp_db,
            metadata=metadata,
            artwork_bytes=artwork_bytes,
        )
        return out_path.read_bytes(), analysis
    finally:
        safe_unlink(in_path)
        safe_unlink(out_path)


if __name__ == "__main__":
    import sys

    logging.basicConfig(level=logging.INFO, format="%(levelname)s %(message)s")

    if len(sys.argv) < 2:
        print("Usage: python dsp_chain.py <input_audio> [genre] [output.wav]")
        sys.exit(1)

    src = Path(sys.argv[1])
    genre = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_GENRE
    dest = Path(sys.argv[3]) if len(sys.argv) > 3 else src.with_stem(src.stem + "_mastered")

    if src.exists() and src.stat().st_size <= MAX_UPLOAD_BYTES:
        analysis = master_audio_file(src, dest, genre)
    else:
        raw = src.read_bytes()
        out, analysis = master_audio(raw, genre)
        dest.write_bytes(out)

    print(f"✓ Mastered → {dest}")
    print(
        f"  LUFS={analysis['lufs']} | dBTP={analysis['dbtp']} | "
        f"DR={analysis['dr']} dB | {analysis['duration']}s"
    )
