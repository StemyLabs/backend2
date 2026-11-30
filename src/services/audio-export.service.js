import { spawn } from "child_process";
import crypto from "crypto";
import fs from "fs";
import fsp from "fs/promises";
import path from "path";
import ffmpegPath from "ffmpeg-static";
import NodeID3 from "node-id3";
import { getMasterOutputPath, MASTER_TMP_DIR } from "../utils/master-temp.js";
import { getDownloadUrl, readLocalStorage } from "./storage.service.js";
import { getLocalDownloadPath } from "./queue.service.js";

const mp3Cache = new Map();
const METADATA_SKIP_KEYS = new Set(["progress", "progressLabel"]);

const metadataHash = (metadata) => {
  if (!metadata || typeof metadata !== "object") return "";
  const cleaned = {};
  for (const [key, value] of Object.entries(metadata)) {
    if (METADATA_SKIP_KEYS.has(key)) continue;
    if (value == null || String(value).trim() === "") continue;
    cleaned[key] = String(value).trim();
  }
  return crypto
    .createHash("sha256")
    .update(JSON.stringify(cleaned, Object.keys(cleaned).sort()))
    .digest("hex")
    .slice(0, 16);
};

const sidecarPath = (masterId) => path.join(MASTER_TMP_DIR, `${masterId}.mp3.meta`);

const readSidecarHash = async (masterId) => {
  try {
    return (await fsp.readFile(sidecarPath(masterId), "utf8")).trim();
  } catch {
    return null;
  }
};

const writeSidecarHash = async (masterId, hash) => {
  if (!hash) return;
  await fsp.writeFile(sidecarPath(masterId), hash, "utf8");
};

const guessImageMime = (buffer) => {
  if (!buffer || buffer.length < 4) return "image/jpeg";
  if (buffer[0] === 0x89 && buffer[1] === 0x50) return "image/png";
  if (buffer[0] === 0xff && buffer[1] === 0xd8) return "image/jpeg";
  if (buffer[0] === 0x47 && buffer[1] === 0x49) return "image/gif";
  if (buffer[0] === 0x52 && buffer[1] === 0x49) return "image/webp";
  return "image/jpeg";
};

export const resolveArtworkBuffer = async (masterId, metadata) => {
  // 1. Check local disk for masterId artwork cache
  if (masterId) {
    for (const ext of [".png", ".jpg", ".jpeg", ".webp"]) {
      const p = path.join(MASTER_TMP_DIR, `${masterId}-artwork${ext}`);
      if (fs.existsSync(p)) {
        try {
          const buf = await fsp.readFile(p);
          if (buf?.length) return buf;
        } catch {}
      }
    }
  }

  // 2. Check metadata.artworkUrl
  const artUrl = metadata?.artworkUrl;
  if (!artUrl) return null;

  try {
    // 2a. local:// URL
    if (artUrl.startsWith("local://")) {
      const localBuf = await readLocalStorage(artUrl);
      if (localBuf?.length) return localBuf;
      const fallbackP = path.join(MASTER_TMP_DIR, path.basename(artUrl));
      if (fs.existsSync(fallbackP)) {
        const buf = await fsp.readFile(fallbackP);
        if (buf?.length) return buf;
      }
    }

    // 2b. direct http(s) URL
    if (artUrl.startsWith("http://") || artUrl.startsWith("https://")) {
      const resp = await fetch(artUrl);
      if (resp.ok) {
        return Buffer.from(await resp.arrayBuffer());
      }
    }

    // 2c. R2 / S3 signed URL
    const signedUrl = await getDownloadUrl(artUrl);
    if (signedUrl && signedUrl !== artUrl) {
      const resp = await fetch(signedUrl);
      if (resp.ok) {
        return Buffer.from(await resp.arrayBuffer());
      }
    }
  } catch (err) {
    console.warn("[DOWNLOAD] Failed to resolve artwork buffer:", err.message);
  }

  return null;
};

export const fetchArtworkBuffer = (metadata) => resolveArtworkBuffer(null, metadata);

export const buildId3Tags = (metadata, artworkBuffer = null) => {
  const meta = metadata && typeof metadata === "object" ? metadata : null;
  if (!meta && !artworkBuffer) return null;

  const tags = {};
  const set = (key, val) => {
    if (val != null && String(val).trim()) tags[key] = String(val).trim();
  };

  if (meta) {
    set("title", meta.title);
    set("artist", meta.artist);
    set("album", meta.album);
    set("year", meta.year);
    set("trackNumber", meta.track);
    set("genre", meta.genre);
    set("composer", meta.composer);
    const copyright =
      meta.copyright ||
      (meta.copyrightYear ? `℗ ${meta.copyrightYear}` : null);
    set("copyright", copyright);
    if (meta.isrc) tags.ISRC = String(meta.isrc).trim();
    set("publisher", meta.publisher || meta.label);
    set("bpm", meta.bpm);
    if (meta.key) {
      tags.initialKey = String(meta.key).trim();
    }

    const commentParts = [];
    if (meta.comment) commentParts.push(String(meta.comment));
    if (meta.upc) commentParts.push(`UPC:${meta.upc}`);
    if (meta.explicit) commentParts.push(`Content:${meta.explicit}`);
    if (meta.label && meta.publisher && meta.label !== meta.publisher) {
      commentParts.push(`Label:${meta.label}`);
    } else if (meta.label && !meta.publisher) {
      commentParts.push(`Label:${meta.label}`);
    }
    if (commentParts.length) {
      set("comment", { language: "eng", text: commentParts.join(" | ") });
    }

    if (meta.upc) {
      tags.userDefinedText = [
        ...(Array.isArray(tags.userDefinedText) ? tags.userDefinedText : []),
        { description: "UPC", value: String(meta.upc).trim() },
      ];
    }
  }

  if (artworkBuffer?.length) {
    const mime = guessImageMime(artworkBuffer);
    tags.image = {
      mime,
      type: { id: 3, name: "front cover" },
      description: "Cover",
      imageBuffer: artworkBuffer,
    };
  }

  return Object.keys(tags).length ? tags : null;
};

const findRiffStart = (buf) => {
  if (!buf || buf.length < 12) return -1;
  if (buf.subarray(0, 4).toString("ascii") === "RIFF" && buf.subarray(8, 12).toString("ascii") === "WAVE") {
    return 0;
  }
  // Repair WAVs corrupted by prepended ID3v2 header
  if (buf.subarray(0, 3).toString("ascii") === "ID3" && buf.length >= 10) {
    const id3Size =
      ((buf[6] & 0x7f) << 21) |
      ((buf[7] & 0x7f) << 14) |
      ((buf[8] & 0x7f) << 7) |
      (buf[9] & 0x7f);
    const riffOffset = 10 + id3Size;
    if (
      riffOffset + 12 <= buf.length &&
      buf.subarray(riffOffset, riffOffset + 4).toString("ascii") === "RIFF" &&
      buf.subarray(riffOffset + 8, riffOffset + 12).toString("ascii") === "WAVE"
    ) {
      return riffOffset;
    }
  }
  return -1;
};

const makeRiffChunk = (fourCC, payload) => {
  const pad = payload.length % 2 === 1 ? Buffer.from([0]) : Buffer.alloc(0);
  const header = Buffer.alloc(8);
  header.write(fourCC, 0, 4, "ascii");
  header.writeUInt32LE(payload.length, 4);
  return Buffer.concat([header, payload, pad]);
};

const buildRiffListInfoChunk = (metadata) => {
  if (!metadata || typeof metadata !== "object") return null;
  const copyright =
    metadata.copyright ||
    (metadata.copyrightYear ? `℗ ${metadata.copyrightYear}` : null);
  const commentParts = [];
  if (metadata.comment) commentParts.push(String(metadata.comment));
  if (metadata.upc) commentParts.push(`UPC:${metadata.upc}`);
  if (metadata.explicit) commentParts.push(`Content:${metadata.explicit}`);
  if (metadata.bpm) commentParts.push(`BPM:${metadata.bpm}`);
  if (metadata.key) commentParts.push(`Key:${metadata.key}`);
  if (metadata.label) commentParts.push(`Label:${metadata.label}`);

  const fields = [
    ["INAM", metadata.title],
    ["IART", metadata.artist],
    ["IPRD", metadata.album],
    ["ICRD", metadata.year],
    ["IGNR", metadata.genre],
    ["ICOP", copyright],
    ["ISRC", metadata.isrc],
    ["ITRK", metadata.track],
    ["ICMW", metadata.composer],
    ["ICMT", commentParts.length ? commentParts.join(" | ") : null],
    ["IPUB", metadata.publisher || metadata.label],
  ];

  const subchunks = [];
  for (const [id, val] of fields) {
    const str = val != null ? String(val).trim() : "";
    if (!str) continue;
    const raw = Buffer.from(`${str}\0`, "utf8");
    subchunks.push(makeRiffChunk(id, raw));
  }
  if (!subchunks.length) return null;
  return makeRiffChunk("LIST", Buffer.concat([Buffer.from("INFO", "ascii"), ...subchunks]));
};

/** Read ID3 tags from inside a WAV RIFF `id3 ` chunk (or prepended ID3 if legacy). */
export const readWavId3Tags = async (wavPath) => {
  if (!fs.existsSync(wavPath)) return null;
  try {
    const buf = await fsp.readFile(wavPath);
    const riffStart = findRiffStart(buf);
    if (riffStart < 0) return null;
    let pos = riffStart + 12;
    while (pos + 8 <= buf.length) {
      const ckId = buf.subarray(pos, pos + 4).toString("ascii");
      const ckSize = buf.readUInt32LE(pos + 4);
      const dataStart = pos + 8;
      const dataEnd = Math.min(buf.length, dataStart + ckSize);
      if (ckId.toLowerCase() === "id3 ") {
        return NodeID3.read(buf.subarray(dataStart, dataEnd));
      }
      pos = dataStart + ckSize + (ckSize % 2);
    }
    if (riffStart > 0) {
      return NodeID3.read(buf.subarray(0, riffStart));
    }
  } catch {}
  return null;
};

/** Strip any prepended ID3v2 header before RIFF...WAVE if present. */
export const repairWavHeaderIfNeeded = async (wavPath) => {
  if (!fs.existsSync(wavPath)) return false;
  const buf = await fsp.readFile(wavPath);
  const riffStart = findRiffStart(buf);
  if (riffStart <= 0) return false;
  const cleanBuf = buf.subarray(riffStart);
  await fsp.writeFile(wavPath, cleanBuf);
  console.log(`[WAV] Repaired prepended ID3 header (${riffStart} bytes stripped) on ${path.basename(wavPath)}`);
  return true;
};

/** Embed LIST/INFO and ID3v2 (`id3 `) chunk INSIDE the WAV RIFF container (never in front of RIFF). */
export const embedWavMetadata = async (wavPath, metadata, artworkBuffer = null) => {
  if (!fs.existsSync(wavPath)) return false;
  let artBuf = artworkBuffer;
  if (!artBuf && metadata?.artworkUrl) {
    artBuf = await resolveArtworkBuffer(null, metadata);
  }
  const tags = buildId3Tags(metadata, artBuf);
  if (!tags) return false;

  try {
    const rawBuf = await fsp.readFile(wavPath);
    const riffStart = findRiffStart(rawBuf);
    if (riffStart < 0) {
      console.warn(`[WAV] Invalid RIFF/WAVE header, skipping metadata embed: ${path.basename(wavPath)}`);
      return false;
    }

    const riffBuf = riffStart > 0 ? rawBuf.subarray(riffStart) : rawBuf;
    const chunks = [riffBuf.subarray(0, 12)];
    let pos = 12;

    while (pos + 8 <= riffBuf.length) {
      const ckId = riffBuf.subarray(pos, pos + 4).toString("ascii");
      const ckSize = riffBuf.readUInt32LE(pos + 4);
      const ckEnd = Math.min(riffBuf.length, pos + 8 + ckSize + (ckSize % 2));

      const isOldId3 = ckId.toLowerCase() === "id3 ";
      const isOldInfo =
        ckId === "LIST" &&
        pos + 12 <= riffBuf.length &&
        riffBuf.subarray(pos + 8, pos + 12).toString("ascii") === "INFO";

      if (!isOldId3 && !isOldInfo) {
        chunks.push(riffBuf.subarray(pos, ckEnd));
      }
      pos = ckEnd;
    }

    const infoChunk = buildRiffListInfoChunk(metadata);
    if (infoChunk) chunks.push(infoChunk);

    const id3Buffer = NodeID3.create(tags);
    if (id3Buffer?.length) {
      chunks.push(makeRiffChunk("id3 ", id3Buffer));
    }

    const outBuf = Buffer.concat(chunks);
    outBuf.writeUInt32LE(outBuf.length - 8, 4);
    await fsp.writeFile(wavPath, outBuf);

    console.log(
      `[WAV] Embedded RIFF-safe LIST/INFO + id3 chunk: ${path.basename(wavPath)} (art=${artBuf ? artBuf.length + " bytes" : "none"})`
    );
    return true;
  } catch (err) {
    console.warn(`[WAV] Failed to embed RIFF-safe metadata: ${err.message}`);
    return false;
  }
};

/** Write ID3v2 tags onto an MP3 from master metadata (incl. ISRC, composer, copyright, cover art). */
export const embedMp3Metadata = async (mp3Path, metadata, artworkBuffer = null) => {
  let artBuf = artworkBuffer;
  if (!artBuf && metadata?.artworkUrl) {
    artBuf = await resolveArtworkBuffer(null, metadata);
  }
  const tags = buildId3Tags(metadata, artBuf);
  if (!tags) return;

  const ok = NodeID3.update(tags, mp3Path);
  if (!ok) {
    throw new Error("Failed to embed ID3 metadata into MP3");
  }
  console.log(`[MP3] Embedded ID3 metadata & cover art: ${path.basename(mp3Path)} (art=${artBuf ? artBuf.length + " bytes" : "none"})`);
};

/** Resolve local mastered WAV if it exists on disk. */
export const resolveLocalWavPath = (master) => {
  const cached = getLocalDownloadPath(master.id);
  if (cached && fs.existsSync(cached)) return cached;

  const standardPath = getMasterOutputPath(master.id);
  if (fs.existsSync(standardPath)) return standardPath;

  if (master.outputUrl?.startsWith("local://")) {
    const key = master.outputUrl.replace("local://", "");
    const diskPath = path.join(MASTER_TMP_DIR, path.basename(key));
    if (fs.existsSync(diskPath)) return diskPath;
  }

  return null;
};

/** Ensure WAV exists locally — download from R2 when needed (for MP3 conversion). */
export const ensureWavOnDisk = async (master) => {
  const existing = resolveLocalWavPath(master);
  if (existing) return existing;

  if (!master.outputUrl || master.outputUrl.startsWith("local://")) {
    return null;
  }

  const dest = getMasterOutputPath(master.id);
  const signedUrl = await getDownloadUrl(master.outputUrl);
  const resp = await fetch(signedUrl);
  if (!resp.ok) {
    throw new Error(`Failed to fetch master WAV from storage (${resp.status})`);
  }
  await fsp.writeFile(dest, Buffer.from(await resp.arrayBuffer()));
  console.log("[DOWNLOAD] Cached WAV from storage for", master.id);
  return dest;
};

const runFfmpeg = (args) =>
  new Promise((resolve, reject) => {
    const candidates = [
      process.env.FFMPEG_PATH,
      ffmpegPath,
      "ffmpeg",
    ].filter(Boolean);

    let lastError = null;

    const tryCandidate = (index) => {
      if (index >= candidates.length) {
        reject(lastError || new Error("FFmpeg binary not available"));
        return;
      }
      const bin = candidates[index];
      try {
        const proc = spawn(bin, args, { windowsHide: true });
        let stderr = "";
        proc.stderr.on("data", (chunk) => {
          stderr += chunk.toString();
        });
        proc.on("error", (err) => {
          lastError = err;
          tryCandidate(index + 1);
        });
        proc.on("close", (code) => {
          if (code === 0) resolve();
          else reject(new Error(stderr.trim() || `FFmpeg exited with code ${code}`));
        });
      } catch (err) {
        lastError = err;
        tryCandidate(index + 1);
      }
    };

    tryCandidate(0);
  });

const isMp3CacheValid = async (masterId, wavPath, metaHash) => {
  const outPath = path.join(MASTER_TMP_DIR, `${masterId}.mp3`);
  if (!fs.existsSync(outPath)) return false;

  const wavStat = await fsp.stat(wavPath);
  const mp3Stat = await fsp.stat(outPath);
  if (mp3Stat.mtimeMs < wavStat.mtimeMs) return false;

  const storedHash = await readSidecarHash(masterId);
  if (metaHash && storedHash !== metaHash) return false;

  return true;
};

/** Convert mastered WAV to MP3 and embed full ID3 metadata from master record. */
export const getMasterMp3Path = async (masterId, wavPath, metadata = null) => {
  const metaHash = metadataHash(metadata);

  const cached = mp3Cache.get(masterId);
  if (cached && fs.existsSync(cached) && (await isMp3CacheValid(masterId, wavPath, metaHash))) {
    return cached;
  }

  const outPath = path.join(MASTER_TMP_DIR, `${masterId}.mp3`);
  if (await isMp3CacheValid(masterId, wavPath, metaHash)) {
    mp3Cache.set(masterId, outPath);
    return outPath;
  }

  const artworkBuffer = await resolveArtworkBuffer(masterId, metadata);

  await runFfmpeg([
    "-y",
    "-i",
    wavPath,
    "-codec:a",
    "libmp3lame",
    "-b:a",
    "320k",
    "-map_metadata",
    "0",
    "-id3v2_version",
    "3",
    outPath,
  ]);

  await embedMp3Metadata(outPath, metadata, artworkBuffer);

  const verify = NodeID3.read(outPath);
  if (artworkBuffer && !verify?.image?.imageBuffer) {
    console.warn("[MP3] Artwork embed verification failed — image missing after write for master", masterId);
  } else if (artworkBuffer) {
    console.log("[MP3] Artwork verified in MP3 tags:", verify.image.imageBuffer.length, "bytes");
  }

  await writeSidecarHash(masterId, metaHash);

  mp3Cache.set(masterId, outPath);
  return outPath;
};

export const getMasterMp3PathIfExists = async (masterId, wavPath, metadata = null) => {
  const metaHash = metadataHash(metadata);
  const cached = mp3Cache.get(masterId);
  if (cached && fs.existsSync(cached)) {
    if (!wavPath || (await isMp3CacheValid(masterId, wavPath, metaHash))) {
      return cached;
    }
  }

  const outPath = path.join(MASTER_TMP_DIR, `${masterId}.mp3`);
  if (!fs.existsSync(outPath)) return null;
  if (wavPath && !(await isMp3CacheValid(masterId, wavPath, metaHash))) return null;

  mp3Cache.set(masterId, outPath);
  return outPath;
};
