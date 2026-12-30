> **AI-generated document — start.** This plan was written autonomously by an
> AI agent (Claude), based on `IDEA.md`, the code in this repository (commit
> `c639375e5b`) and the public discussion on GitHub. Per [AGENTS.md](AGENTS.md),
> review it before reusing any part of it in an issue, on Zulip or in a PR.

# Plan: keep cue points, beatgrids and playlists when files are renamed or moved

**Idea:** recognise a file after it was renamed, moved and/or re-tagged by a
checksum of its *audio data only* (tags excluded), and re-link it to the
existing track instead of treating it as a new one.

Tracking issue: [mixxxdj/mixxx#16754](https://github.com/mixxxdj/mixxx/issues/16754)

## Contents

1. [Summary](#1-summary)
2. [What Mixxx does today (verified)](#2-what-mixxx-does-today-verified)
3. [Prior discussion and related work](#3-prior-discussion-and-related-work)
4. [Goals and non-goals](#4-goals-and-non-goals)
5. [Design](#5-design)
6. [Validation done while writing this plan](#6-validation-done-while-writing-this-plan)
7. [Implementation: phases, steps and effort](#7-implementation-phases-steps-and-effort)
8. [Testing: what automated tests can and cannot cover](#8-testing-what-automated-tests-can-and-cannot-cover)
9. [Edge cases and limitations](#9-edge-cases-and-limitations)
10. [Open questions for the maintainers](#10-open-questions-for-the-maintainers)
11. [How to move this forward](#11-how-to-move-this-forward)
12. [Performance: measurements and estimates](#12-performance-measurements-and-estimates)
13. [Trying a test build safely, and reverting the database](#13-trying-a-test-build-safely-and-reverting-the-database)
14. [Appendix: code map](#appendix-code-map)

---

## 1. Summary

- **Today:** tracks have an integer id, and everything Mixxx knows about a
  track (cues, beatgrid, playlists, crates, history…) hangs off that id. But the
  library scanner recognises a file **only by its path**. After a scan,
  `TrackDAO::detectMovedTracks()` re-links missing tracks to new ones **only if
  the file name is unchanged** and the duration matches within about 1 second.
  Moving files mostly works. **Renaming files does not.** The old track then
  sits in *Missing Tracks* with all its data, and the renamed file is added as
  a new, empty track.
- **Proposal:** store a checksum of each file's **encoded audio data, with tags
  and container metadata excluded**, in two new nullable columns of
  `track_locations`. At the end of a scan, a missing track whose checksum equals
  that of a newly found file is re-linked to it, using the re-link code that
  already exists. A file with the same checksum as a track that still exists is
  a duplicate. It gets reported, not merged.
- **No primary key change.** One additive, backwards-compatible schema revision
  (three SQL statements). Older Mixxx versions can still open the database.
- **Each file is hashed once.** New files are hashed by the scan that finds
  them. Existing tracks are hashed once, by a **first full run**: a library
  scan that starts at the first start with the option. It shows the scan's
  progress window, can be cancelled, and Mixxx stays usable meanwhile. If it's
  cancelled, it carries on at the next start. After it has completed, scans
  that find no new files don't get slower, and nothing hashes at startup or in
  the background.
- **Performance** ([section 12](#12-performance-measurements-and-estimates)).
  - A scan that finds **2000 new MP3s** (16 GB) takes an estimated
    **40–100 s** on an SSD today.
  - Hashing every new file adds about **+35–45 s on a SATA SSD**,
    **+2 min on a hard disk** or **+9 min on USB 2**. FLAC takes about 3.75× as
    long.
  - This isn't extra work overall. Every file has to be hashed before it is
    renamed, or the rename can't be detected, so it's done once, up front.
- **Hash algorithm: MD5** (decided). Qt's SHA-256 is about 3× slower.
- **Opt-in with `--enable-audio-hashing`** (decided,
  [section 5.10](#510-opt-in-the---enable-audio-hashing-command-line-option)).
  Without this command-line option Mixxx behaves exactly as today: no hashing,
  no re-linking by checksum, and no schema change.
- **Renaming or moving files while Mixxx is running is fine**
  ([section 5.9](#59-renaming-and-moving-files-while-mixxx-is-running)). Mixxx
  doesn't watch the file system, so nothing happens until the next rescan,
  which then re-links the files as if Mixxx had been closed. The one gap is a
  track that is loaded in a deck at the time: the database is re-linked
  correctly, but the in-memory track keeps the old path until it is unloaded.
  Step 1.4 fixes that.
- **Trying it safely** ([section 13](#13-trying-a-test-build-safely-and-reverting-the-database)):
  run a test build with a copy of the settings folder, or back up first.
  Before installing a newer official version, restore the backup or run the
  tested revert script.
- **Two phases.**
  - **Phase 1 has no UI changes** and, when `--enable-audio-hashing` is given,
    always accepts track moves. Re-links show up in the "N moved track(s)
    detected" scan summary that already exists.
  - **Phase 2 adds the UI**: settings, finer summaries, a duplicates view,
    optional review before re-linking, and searching a folder for missing tracks.
  - Rough effort, for an experienced Mixxx C++ contributor and excluding review
    time: Phase 1 about **2–4 weeks**, Phase 2 about **1–8 weeks** depending on
    which UI items are wanted ([section 7](#7-implementation-phases-steps-and-effort)).
- **Tests:** the logic that decides what gets re-linked can be tested
  automatically and completely. What depends on the outside world cannot:
  third-party tag editors, disk speed during live playback, and
  platform-specific decoders. Those need the manual test plan
  ([section 8](#8-testing-what-automated-tests-can-and-cannot-cover)).
- **Validated while writing this plan** (no C++ was compiled, see section 6). A
  throw-away prototype of the per-format rules gave an **unchanged checksum for
  47 of 47 simulated tag edits** across all 10 container types Mixxx supports. It
  gave a **changed checksum for a 1-byte audio change in 21 of 21** test files.
  The proposed migration and matching query were also run against a database
  built from `res/schema.xml`.
- **Found along the way:** a pre-existing bug in `detectMovedTracks()` that can
  delete a track that was just re-linked ([section 2.5](#25-pre-existing-bug-a-re-linked-track-can-be-taken-over-and-deleted)).
  Fixing it is a good, small, independent first step.

---

## 2. What Mixxx does today (verified)

### 2.1 How a track is identified

From `res/schema.xml` and `src/library/dao/trackdao.cpp`:

```text
track_locations (one row per file path)      library (one row per track)
---------------------------------------      ---------------------------
id          INTEGER PRIMARY KEY   <-------   location   INTEGER   (link to track_locations.id)
location    TEXT UNIQUE  (full path)         id         INTEGER PRIMARY KEY  <--+
filename, directory, filesize                artist, title, bpm, beats, key,    |
fs_deleted          (1 = file missing)       rating, timesplayed, color, ...    |
needs_verification  (used during a scan)                                        |
                                                                                |
cues.track_id, PlaylistTracks.track_id, crate_tracks.track_id,                  |
track_analysis.track_id (waveforms) ---------------------------------------------+
```

- The primary key of a track is `library.id`, an integer, **not** the path. All
  Mixxx-only data references it. (`track_analysis` is declared as referencing
  `track_locations(id)` in the schema, but `AnalysisDao` actually uses the
  library track id.)
- SQLite foreign keys are not enabled. These links are maintained by code only.
- The path (`track_locations.location`, `UNIQUE`) is the only thing the scanner
  uses to decide whether a file is already known.

### 2.2 What a library scan does with a renamed or moved file

1. All known locations are marked `needs_verification = 1`.
2. The library folders are walked. A folder whose *list of file names* is
   unchanged is skipped. The `LibraryHashes` table holds a SHA-256 of the file
   names, unrelated to the audio content. In changed folders, every path not yet
   in `track_locations` is **added as a new track** with a new id, and its tags
   are read: `LibraryScanner::slotAddNewTrack()` → `TrackDAO::addTracksAddFile()`.
3. `LibraryScanner::cleanUpScan()` then runs in one transaction. It marks seen
   files as present and checks files outside the library folders. Everything not
   seen gets `fs_deleted = 1` and shows up under *Missing Tracks*. Then it calls
   `TrackDAO::detectMovedTracks()`.
4. `detectMovedTracks()` handles each missing track like this:
   - It considers the tracks **added in this scan** with the **same file name**
     and a duration within about 1 s.
   - If several match, it prefers the longest common path suffix.
   - It deletes the new `library` row, points the old `library` row at the new
     `track_locations` row, and deletes the old `track_locations` row.
   - It emits `tracksRelocated`, so tracks in decks and in memory are updated.

   The track keeps its id, so cues, playlists, crates and history survive.

### 2.3 What this means in practice

| What the user did outside Mixxx | Result today |
|---|---|
| Moved files to another library folder, same file names | Re-linked ✅ (if the stored durations agree within ~1 s) |
| Renamed a folder | Usually re-linked ✅ (but see [#11053](https://github.com/mixxxdj/mixxx/issues/11053): 3 of 7 not recognised) |
| Renamed files (Picard, MusicBee, beets, Mp3tag naming schemes, file manager) | ❌ New empty track; the old one goes to *Missing Tracks* |
| Moved **and** renamed | ❌ |
| Two missing tracks with the same file name, only one reappears | ❌ Can delete a re-linked track (section 2.5) |
| Copied files to the new place, scanned, then deleted the originals | ❌ The copies were "added" in an earlier scan, so they are not candidates |
| Moved files somewhere that is not a library folder | ❌ Never scanned |
| Moved or renamed a whole library root folder | Manual: Preferences → Library → *Relink* (`DirectoryDAO::relocateDirectory()`) ✅ |

The data of a "lost" track is not deleted. It stays attached to the track in
*Missing Tracks* until that track is purged. This is what makes automatic
re-linking possible.

### 2.4 The assumptions in IDEA.md, checked

| IDEA.md says | Verdict |
|---|---|
| "The primary key is based around the track's location and name" | **Partly.** The key is an integer and all data references it, but the scanner identifies files *only* by path, so in effect identity is the path. |
| "Renamed or moved → appears as a new track, all cue points etc. lost" | **Renamed: yes. Moved (same name): usually not.** The data is orphaned in *Missing Tracks*, not deleted. |
| "Renaming a directory with 1000 tracks will lose a lot" | **Usually not**, because the file names stay the same, with known exceptions (#11053). Renaming the *files* is what breaks it. |
| "There must be code that extracts only the music data" | **Not in a usable form.** The decoders produce *decoded samples*, using different libraries per format and platform: libmad, FFmpeg, libFLAC, libvorbis, opusfile, libsndfile, WavPack, CoreAudio on macOS, Media Foundation on Windows. Hashing decoded samples would give different results across platforms and library versions, and needs a full decode. TagLib knows where tags are, but has no common "audio byte range" API. **A small new component is needed** (section 5.1). |
| "Changing the schema is a big breaking change; maybe add a new table" | **No primary key change is needed.** Adding nullable columns is the normal way Mixxx evolves its schema (25 of the 40 revisions add columns), and it stays compatible with older versions. Column vs. new table: see [5.3](#53-where-to-store-it-column-vs-new-table). |
| "Nothing ever modifies the actual music data" | **True for tag editors**, verified for every format (section 6). A few tools do change audio: mp3gain/aacgain, re-encoding, trimming, FLAC re-compression, some "repair" tools. Those files are simply not matched by checksum and fall back to today's behaviour. They are never matched *wrongly*. |

### 2.5 Pre-existing bug: a re-linked track can be taken over and deleted

In `detectMovedTracks()`, once missing track **A** is re-linked to the new
location **L**, L stays in the candidate list. Suppose another missing track
**B** has the same file name and a duration within ~1 s, and no better
candidate. B is then re-linked to L as well. Because L's library row is now A's
row, **A's library row is deleted** (`DELETE FROM library WHERE id=:newid`),
and A's cues and playlist entries are left pointing at a track that no longer
exists.

**How it was reproduced:** by replaying the exact SQL of `detectMovedTracks()`
against a database built from `res/schema.xml`. The setup had two missing
`01 Intro.mp3` files: Album A's copy was moved and Album B's was deleted.
Afterwards only "Intro (Album B)" was left, pointing at Album A's file, and
Album A's cue was orphaned.

**Not yet confirmed in C++**, because there is no build environment here. A
regression test in `src/test/trackdao_test.cpp` should be the first step.

**Fix:** remember which new locations were already used and skip them. This is
step 1.0 below, independent of the checksum work. It matters even more once
matching improves.

---

## 3. Prior discussion and related work

- [#16754](https://github.com/mixxxdj/mixxx/issues/16754): this proposal.
- [#9424](https://github.com/mixxxdj/mixxx/issues/9424) (2018): the same idea.
  A maintainer recalled that content hashing existed around Mixxx 1.9 and was
  removed because hashing *every file during every scan* made scanning slow.
  The design below never does that.
- [#9881](https://github.com/mixxxdj/mixxx/issues/9881): a maintainer's list of
  requirements. Tags change; files change outside Mixxx; timestamps are
  unreliable; files can be moved and modified at the same time (e.g. beets).
  All four are covered: the checksum ignores tags, needs no timestamps, and
  survives a move combined with re-tagging.
- [#11053](https://github.com/mixxxdj/mixxx/issues/11053): folder renamed, some
  tracks not recognised as moved.
- Draft [PR #14507](https://github.com/mixxxdj/mixxx/pull/14507): detects
  renamed files by title and duration. In its discussion, maintainers suggested
  the "first sound" position as an extra signal and a manual re-link feature as
  a first step. The checksum pass should run **before** such heuristics, which
  stay useful as a fallback for tracks without a checksum.
- GSoC 2026 CMRT [#16607](https://github.com/mixxxdj/mixxx/issues/16607):
  full-track Chromaprint fingerprints, AcoustID, and grouping of identical
  masterings. Its PRs are in review and **claim schema revisions 41–43**. It
  solves a different problem (see below), but both projects need to coordinate
  schema numbering and any UI for duplicates.

### 3.1 Recurring misunderstandings, and answers

Reusable when replying on the issue:

| Concern raised | Answer |
|---|---|
| "The MD5 changes whenever a tag changes" | The checksum covers only the encoded audio. Tags, cover art, padding and chunk order are excluded. Checked: 47 of 47 tag edits left it unchanged, while the whole-file MD5 changed every time. |
| "Hashing every file during scanning made the scanner slow" | Each file is hashed **once**. A normal scan only hashes the files it finds new. Existing tracks are hashed by one full run when the feature is turned on, and never again. |
| "20,000 tracks × 0.1 s = half an hour before a gig" | That cost is paid once, by the first full run, at the first start with the feature turned on (an opt-in). It runs in the scanner's thread with the scan's progress window and Cancel button, and Mixxx stays usable. If cancelled, it continues at the next start until done. After that, nothing hashes at startup or in the background. |
| "AcoustID/Chromaprint (CMRT) will solve this" | It's a different job. A fingerprint recognises *the same recording or mastering*, even after re-encoding. That is fuzzy, needs full decoding and a threshold, and is opt-in. A checksum recognises *the same file content*: exact, no false matches, no decoding, the same on every platform, and cheap. For re-linking a renamed file, exact is what's needed. The two complement each other. |
| "Traktor uses AUDIO_ID (a waveform thumbnail)" | That is a perceptual fingerprint of decoded audio, with the same trade-offs as above. |
| "Match on title/artist/MusicBrainz ID" | Metadata is exactly what people change when they reorganise. It works as a fallback (PR #14507), not as an identity. |
| "Use the first-sound position" | Useful as a secondary check, but it only exists after analysis and depends on the decoder. |

---

## 4. Goals and non-goals

**Goals**

1. A file that is renamed and/or moved inside the library folders, and possibly
   re-tagged, is re-linked automatically on the next scan. It keeps cues,
   hotcues, loops, beatgrid, key, play counts, history, playlists, crates,
   rating, colour and comments.
2. Normal scans and startup get no measurably slower.
3. **No wrong re-links.** Only exact identity is used for the new pass.
4. One additive, backwards-compatible schema change.
5. Checksums are independent of platform and decoder version.
6. Files with byte-identical audio are reported as duplicates.

**Non-goals for the first version**

- Matching re-encoded, transcoded, trimmed or gain-changed files. That is the
  CMRT project's territory.
- Merging two existing tracks automatically.
- Finding files moved outside the library folders. A manual "search this folder"
  feature comes with the UI phase (step 2.6).
- Changing primary keys or the meaning of existing tables.

---

## 5. Design

### 5.1 What exactly gets hashed

**Rule: hash every byte that can affect the decoded audio *or the position of
samples*. Skip every byte that tag editors write.**

The second half matters because cue points and beatgrids are stored as sample
positions. Two files with the same checksum must decode to the same samples at
the same positions, or re-linked cues would be off. A concrete case: Mixxx's
MP3 decoder **always drops the first MP3 frame**, so that frame must be part of
the checksum. The reason is [explained below](#why-mixxxs-mp3-decoder-drops-the-first-frame).

**A file is only hashed if its content is recognised as its format.** The file
extension alone is never enough, so a text file named `date.mp3` or `date.aac`
gets no checksum.

| Mixxx file types | Container | Hashed | Excluded (what tag editors change) |
|---|---|---|---|
| mp3, mp2 | MPEG audio | From the first valid frame (incl. the LAME/Xing frame) to the start of the trailing tags | ID3v2 at the start (incl. padding/footer); ID3v1, APEv1/v2, Lyrics3v2 and appended ID3v2 at the end |
| aac, adts (ADTS or ADIF), ac3, mpc, wv | Raw stream + tags | Bytes between a leading ID3v2 and the trailing tags. Only if the stream starts with its signature: `wvpk`, `MPCK`/`MP+`, `ADIF`, or, for ADTS and AC-3, a valid frame header followed by a second one | Same as mp3 |
| flac | FLAC | All audio frames after the last metadata block | All metadata blocks (comments, pictures, padding…); ID3 tags added by bad taggers |
| m4a, mp4, m4v, mov, 3gp, stem.mp4 | ISO BMFF | Payload of every top-level `mdat` box (see the open point below) | `moov` incl. `udta/meta/ilst` (tags, cover art), `free`/`skip`. Chunk offsets inside `moov` change when tags grow. |
| ogg (Vorbis, FLAC, Speex), opus | Ogg | Every **packet** except the comment packet, each prefixed with its length | Page headers: tag writers re-paginate and renumber pages, which changes the bytes of *every* following page. Vorbis comment and `OpusTags` packets. |
| wav (incl. RF64/BW64) | RIFF | `fmt ` and `data` chunk payloads | `LIST/INFO`, `id3 `, `bext`, … and chunk order |
| aiff, aifc | IFF | `COMM` and `SSND` chunk payloads | `ID3 `, `NAME`, `AUTH`, `ANNO`, … and chunk order |
| caf | CAF | `desc`, `kuki` (decoder config), `pakt` (priming/remainder frames) and `data` chunks | `info` and the rest |
| wma | ASF | Stream Properties Objects (codec config) from the Header Object, and the Data Object (the audio packets) | The rest of the Header Object (where the tags are) |
| mod, it, s3m, stm, xm, okt | Tracker module | Whole file, only if it has its format's signature (e.g. `M.K.` at 1080 for mod, `IMPM` for it, `SCRM` at 44 for s3m). Old 15-sample MODs have none and get no checksum | Nothing (there is no separate tag area, and Mixxx does not write tags to these) |

Each hashed part is fed to MD5 as a tagged, length-prefixed section, so the
input is unambiguous; Ogg is hashed per logical stream. The exact version-1
rules are documented in `src/sources/audiodigest.h` (step 1.1).

Files that are unknown, unreadable or corrupt get **no checksum** and keep
today's behaviour.

**Open point: MP4 timing metadata.** Two things in `moov` can shift decoded
samples on decoders that use them: the edit list (`elst`) and iTunes' gapless
info (`iTunSMPB`, which is stored *as a tag*). Mixxx's FFmpeg path assumes a
fixed AAC delay of 2112 samples (`soundsourceffmpeg.cpp:46`). It still needs
checking whether CoreAudio (macOS) and Media Foundation (Windows) use per-file
values. If they do, the audio track's `elst` should be added to the checksum.
See [section 10](#10-open-questions-for-the-maintainers).

The rules are **versioned** (`audio_digest_version`, see 5.3). Never change the
rules for an already supported format without bumping the version, because
checksums computed under different rules must never be compared.

#### Why Mixxx's MP3 decoder drops the first frame

- **What the first frame usually is.** Most MP3 encoders (LAME and others) start
  the file with an extra frame: the **Xing/Info header**, which LAME extends
  with a "LAME tag".
  - It is a valid MP3 frame, so a decoder outputs it as one frame of silence:
    1152 samples, about 26 ms at 44.1 kHz.
  - Its content is information about the stream: the number of frames and
    bytes (for the duration of VBR files), a seek table, the encoder delay and
    padding (for gapless playback), and ReplayGain values.
- **Which decoder is affected.** `SoundSourceMp3` decodes MP3s with **libmad**,
  a low-level decoder that knows nothing about this header. Mixxx uses it on
  Linux and Windows when built with libmad. On macOS, CoreAudio is preferred for
  MP3. FFmpeg is the fallback everywhere.
- **What Mixxx does.** To avoid that bit of silence, Mixxx has **always skipped
  the first frame**, since its early days, **without checking whether it really
  is an info frame**.
  - Until 2023 this happened implicitly in the seek code.
  - Commit `e7236a46cd` (January 2023, merged with PR #11168) made it explicit
    and documented it in `src/sources/soundsourcemp3.cpp`: the comment is at
    lines 265–273 and the skip itself at 312–345. The skipped tag is now logged.
- **Side effect.** In MP3s that have *no* info frame (some older encoders, some
  CBR rips), the first real 26 ms of audio are dropped.
- **Why it isn't fixed.** Every MP3 beatgrid, cue point, loop and waveform in
  users' libraries was computed with this offset. Skipping only *real* info
  frames would move everything by 1152 samples in files without one. That would
  silently invalidate analysis data, unless a migration also shifted the stored
  positions for exactly those files. The code comment says the same.
- **Other decoders differ.** FFmpeg's MP3 reader recognises the info frame and
  doesn't output it as audio. Mixxx's CoreAudio source skips the leading
  (priming) frames that CoreAudio reports. So MP3 sample positions already
  depend on the decoder in use. That is a separate, known topic in Mixxx, and
  one more reason the checksum must not depend on any decoder.
- **What it means for this plan.** The first frame decides where samples land
  in Mixxx, so it is **part of the checksum**.
  - If a tool adds, removes or rewrites that frame, the checksum changes and the
    file is *not* re-linked by checksum. That is the safe outcome: re-linking
    would leave every cue about 26 ms off.
  - Tag editors don't touch this frame.
  - The planning prototype had excluded it; this plan corrects that.

### 5.2 Hash algorithm

Any of them would work, since collision attacks don't matter here. Even MD5's
128 bits give an accidental collision chance of about 10⁻²⁷ for a million
tracks. **Speed does matter.** On SSDs the hash is the bottleneck, not the disk.
Qt's `QCryptographicHash` normally uses bundled portable C code with no CPU
speed-ups.

Measured single-threaded on the planning machine, using portable C code like
Qt's (section 12.2):

| Algorithm | Speed |
|---|---|
| BLAKE2b | ~700–740 MB/s |
| MD5 | ~530–590 MB/s |
| SHA-1 | ~290 MB/s |
| SHA-256 | ~200–220 MB/s |

**Decision: MD5** (`QCryptographicHash::Md5`, 16-byte digest stored as a
`BLOB`).
- Collision resistance against attackers is irrelevant here.
- Qt's MD5 is about 2.5× faster than its SHA-256.
- If reviewers object to MD5 on principle, BLAKE2b-256 is a drop-in
  alternative, measured about 25% faster.
- `audio_digest_version` pins the algorithm.

### 5.3 Where to store it: column vs. new table

**Recommended: two nullable columns on `track_locations`.** Proposed schema
revision (the number depends on what lands first, see CMRT above):

```xml
<revision version="41" min_compatible="3">
  <description>
    Add a checksum of the encoded audio data (tags excluded) to each track
    location. It does not change when a file is renamed, moved or re-tagged,
    and is used to re-link renamed/moved files.
    audio_digest_version NULL: not computed yet.
    audio_digest NULL with a version: not computable (unsupported/corrupt).
  </description>
  <sql>
    ALTER TABLE track_locations ADD COLUMN audio_digest BLOB DEFAULT NULL;
    ALTER TABLE track_locations ADD COLUMN audio_digest_version INTEGER DEFAULT NULL;
    CREATE INDEX IF NOT EXISTS idx_track_locations_audio_digest
        ON track_locations (audio_digest);
  </sql>
</revision>
```

Also bump `MixxxDb::kRequiredSchemaVersion` (`src/database/mixxxdb.cpp:17`). The
migration is backwards compatible (`min_compatible` stays 3). Re-applying it
only produces the "duplicate column" error that the schema manager already
ignores, which section 6 tested.

**Why a column rather than a new table:**

- **It's the right place.** The checksum describes *the file at that path*,
  which is what `track_locations` holds (path, file name, size, missing flag).
  `library` holds the track's metadata.
- **Cleanup comes for free.** Purging a track deletes its `track_locations` row,
  so the checksum goes with it. Re-linking keeps the *new* location row, which
  already carries the new file's checksum, and deletes the old one. Nothing has
  to be copied or cleaned up.
- **A side table would need syncing by hand.** With foreign keys off there is no
  `ON DELETE CASCADE`. Purge, `detectMovedTracks()` and
  `DirectoryDAO::relocateDirectory()` would each need extra code. Older Mixxx
  versions, which can open the upgraded database, would leave orphaned or stale
  rows behind.
- **Existing code is unaffected.** No query selects `*` from `track_locations`,
  and the library view lists its columns explicitly, so the new columns are
  invisible to existing code.
- A separate table would only pay off if several digests per file were needed
  (e.g. several algorithms). CMRT uses separate tables because it stores much
  richer data: fingerprints, groups and queues.

**Why a separate version column rather than a prefix in the value** (e.g.
`1:abcd…`):

- **It's the repo's convention.** Every versioned value in the schema has its
  own version column: `beats` + `beats_version`, `keys` + `keys_version`,
  `track_analysis.version`. None stores the version inside the value.
- **The "not computable" state stays simple:** a version without a checksum.
  A prefix would need a special value such as `1:` that every query must know.
- **Finding old versions stays cheap.** Re-hashing after a version change needs
  `audio_digest_version < 2`. With a prefix that becomes string parsing that
  can't use an index, and text sorts `10:` before `2:`.
- **The checksum stays a 16-byte `BLOB`**, about half the size of a text value.
- A prefix's one advantage, that comparing two values also compares their
  versions, is achieved by matching on both columns.

Size: about 32 bytes plus index per track, so a few MB for 100,000 tracks.

### 5.4 When checksums are computed

A checksum is only useful if it was computed **before** the file was renamed,
because the old file is gone afterwards. So existing tracks need checksums up
front.

**Rule:** hashing happens only in a library scan, which shows its progress
window, can be cancelled and leaves Mixxx usable. Never in the background,
never on deck load, and never unannounced.

| # | When | Cost | Covers |
|---|---|---|---|
| T1 | **Every scan:** hash every file *added in this scan*, before matching. | One full read per new file (section 12.4) | Every new file: it is matched against missing tracks now, and protected against later renames |
| F | **First full run:** at the end of a scan, hash every present track that has no checksum of the current version. A scan is started at startup until one has completed (see below). | One-time, proportional to library size (section 12.5) | Every existing track. Also tracks that entered the library without a scan (dragged into a deck or playlist, *Browse*, playlist import), at the next scan |

**F in detail:**

- It is the scan's last step, so cancelling it keeps everything else the scan
  did. It saves in batches of 100, so a cancelled run loses at most one file's
  work, and the next scan carries on with the tracks that are left.
- When a scan with the option completes it,
  `mixxx.audio_digest.existing_tracks_version` in the database's `settings`
  table is set to the current `audio_digest_version`, and
  `mixxx.audio_digest.last_complete_scan_at` to the time of that scan
  (ISO 8601, UTC). Every later scan that ends with every track hashed updates
  the time, so it says when the library was last known to be fully hashed.
  It's logged at startup, for bug reports. **At startup, while that
  value is missing or lower, a scan is started**, so the run is forced and
  continues at every start until done. The flag, not a "tracks without a
  checksum" check, decides this: otherwise one file dragged into a deck would
  start a full library scan at the next start.
- The flag is in the database, not in `mixxx.cfg`, because it describes the
  database: a new database, a restored backup or a reverted one (13.4) gets
  its own first full run. Found while testing: with the flag in `mixxx.cfg`, a
  new database was never hashed at startup.
- The scan's progress bar counts the tracks still to hash, and `mixxx.log`
  logs progress after every batch.
- Bumping `audio_digest_version` starts a new full run at the next start.

**Rejected alternatives**, all because the feature must not cause performance
hits at unexpected times, which is what people already (wrongly) fear from it:

| Alternative | Why not |
|---|---|
| Background job (low priority, pauses while a deck plays) | Runs at times the user didn't choose, competing for the disk with track loading. Also the most code: a worker thread, its own database connection and clean shutdown |
| Hash when a track is loaded into a deck | A track that was already analysed isn't read in full when it's loaded, so this adds a full read of the file just when a DJ loads it, the worst possible moment on a hard disk or USB stick. And it would take ages to cover a whole collection |
| Hash after analysis (`AnalyzerThread`) | Almost free, but runs during a set when a newly added track is loaded. New files are hashed by T1 anyway |
| A separate "compute checksums" action only (menu item or Analyze view) | Leaves existing tracks unprotected until the user finds and runs it, so the feature does nothing for most libraries. Still useful as phase 2 UI (2.1) |
| A standalone one-time tool | Needs packaging for three OSes, must never run while Mixxx has the database open, and most users won't run it |

### 5.5 Matching at the end of a scan

These are the steps in IDEA.md, mapped onto how Mixxx works. "Does the old file
still exist?" is already answered by the scan: a track that wasn't found has
`fs_deleted = 1`.

| A new file's checksum equals… | Action |
|---|---|
| nothing | Normal new track (as today) |
| a track that went missing | **Re-link**: the existing track takes the new path and keeps all its data. In phase 1 this is always accepted. |
| a track whose file still exists | **Duplicate**: report it, change nothing |
| several missing tracks | Re-link the best match (longest common path suffix, then lowest id); the others stay missing |
| a missing track whose library folder is currently unavailable (unplugged drive, network share) | **Do not re-link**: the file isn't moved, the drive is just absent |

#### Examples: what a scan does in each case

**Before** is what the library knows: each track's stored checksum and path.
**On disk at the next scan** is what the scan finds. Checksums are shortened
(`0abcd`, `def12`, `9f3e1`); equal values mean byte-identical audio, whatever
the tags. "Data" means everything Mixxx keeps for a track: cues, beatgrid,
loops, rating, play count, playlist, crate and history entries.

A track is always identified by its path. The checksum is only used to find a
missing track's new path. Two files with the same checksum never share data:
each is its own track.

| # | Case | Before | On disk at the next scan | Today | With this plan |
|---|---|---|---|---|---|
| 1 | Unchanged | `0abcd /a/track1.mp3` | `0abcd /a/track1.mp3` | Nothing changes | Nothing changes |
| 2 | Re-tagged in place | `0abcd /a/track1.mp3` | `0abcd /a/track1.mp3` (new tags) | Same track. New tags are picked up per the sync settings (5.7) | Same as today. The checksum doesn't change, because tags are excluded |
| 3 | Moved, same name | `0abcd /a/track1.mp3` | `0abcd /b/track1.mp3` | Re-linked by file name and length: the path is updated, data kept | Re-linked by checksum: the path is updated, data kept |
| 4 | Renamed | `0abcd /a/track1.mp3` | `0abcd /a/track2.mp3` | `/a/track2.mp3` is added as a new track without data. The old track goes to *Missing Tracks* with its data | **Re-linked**: the path is updated, data kept |
| 5 | Moved, renamed and re-tagged | `0abcd /a/track1.mp3` | `0abcd /b/Artist - Title.mp3` (new tags) | Like 4 | **Re-linked**, like 4 |
| 6 | Copied | `def12 /a/track1.mp3` | `def12 /a/track1.mp3`<br>`def12 /b/track2.mp3` | `/b/track2.mp3` is added as a new track without data | Same as today, and logged as a **duplicate**. The two tracks don't share data. Nothing is merged (5.6) |
| 7 | Copied, then the original deleted, with a scan in between | `def12 /a/track1.mp3` | Scan 1: `def12 /a/track1.mp3`<br>`def12 /b/track1.mp3`<br>Scan 2: `def12 /b/track1.mp3` | Scan 1: like 6. Scan 2: `/a/track1.mp3` goes to *Missing Tracks* and is not re-linked, because `/b/track1.mp3` was not added in this scan | Same as today, plus a duplicate logged in scan 1. Step 3.1 ("pristine" tracks) would re-link it in scan 2. With no scan in between, it's a move (3 or 4) |
| 8 | Deleted | `0abcd /a/track1.mp3` | (nothing) | *Missing Tracks*, data kept | Same as today |
| 9 | Audio changed in place (mp3gain, re-encode, trim) | `0abcd /a/track1.mp3` | `9f3e1 /a/track1.mp3` | Same path, so same track, data kept. Cues may no longer fit the audio | Same as today. The stored checksum `0abcd` is now **stale** and isn't refreshed (step 3.3 would do that), so a later rename of this file isn't re-linked by checksum |
| 10 | Audio changed and moved, same name | `0abcd /a/track1.mp3` | `9f3e1 /b/track1.mp3` | Re-linked by file name and length, if the length is still within 1 s | No checksum match, so today's rule applies: same as today |
| 11 | Audio changed and renamed | `0abcd /a/track1.mp3` | `9f3e1 /a/track2.mp3` | Like 4: new track, old one missing | Same as today. Never a wrong match |
| 12 | No checksum stored yet (the first full run was cancelled before it reached the file), renamed | `----- /a/track1.mp3` | `0abcd /a/track2.mp3` | Like 4 | Same as today. A move with the same name is still re-linked by file name (3) |
| 13 | Two copies, both missing, one comes back | `def12 /a/x/track1.mp3`<br>`def12 /a/y/track1.mp3` | `def12 /b/x/track1.mp3` | Both match the new file. Whichever missing track is processed last ends up with it, and the other track's library row is **deleted**, orphaning its data (bug 2.5) | The best match (`x/track1.mp3`, the longest common path ending, then the lowest id) is re-linked. The other stays in *Missing Tracks* with its data. Needs step 1.0 |
| 14 | Two copies, both moved | `def12 /a/x/track1.mp3`<br>`def12 /a/y/track1.mp3` | `def12 /b/x/track1.mp3`<br>`def12 /b/y/track1.mp3` | Each is re-linked to the file with the longest common path ending, as long as the file names didn't change | Each is re-linked, paired by the longest common path ending, also if the files were renamed. Each file is used only once |
| 15 | Moved and also copied | `0abcd /a/x/track1.mp3` | `0abcd /b/x/track1.mp3`<br>`0abcd /c/track1.mp3` | Re-linked to the best path match. The other file is a new track without data | Same choice. The other file is a new track without data, logged as a **duplicate** |
| 16 | Library folder unavailable (drive unplugged), and the same audio added in another library folder | `0abcd /media/usb/track1.mp3` | `0abcd /music/track1.mp3` (USB drive absent) | Re-linked by file name and length: the USB track moves to `/music/track1.mp3` | **Not re-linked**: `/music/track1.mp3` is a new track without data. The USB track keeps its data and is found again when the drive is back |
| 17 | Two files swap names | `0abcd /a/track1.mp3`<br>`def12 /a/track2.mp3` | `def12 /a/track1.mp3`<br>`0abcd /a/track2.mp3` | Nothing is missing, so nothing is re-linked. Each path keeps its old track, so the data now belongs to the **other file's audio** | Same as today, and **not detected**: stored checksums aren't compared with the files again, so both are now stale |

Changes to `LibraryScanner::cleanUpScan()` and `TrackDAO::detectMovedTracks()`:

```text
after markUnverifiedTracksAsDeleted():
  for each file added in this scan without a checksum:
      hash it and store the result immediately       (T1: progress + cancel)

detectMovedTracks():
  pass 1 (new, exact): candidate pairs = missing tracks JOIN added files
                       ON equal checksum AND equal version
                       skip missing tracks whose library root folder is unavailable
                       sort by path-suffix match; take a pair only if neither
                       side has been used yet; re-link with the existing 3 statements
  pass 2 (existing):   file name + duration, for the tracks that remain,
                       skipping every location already used        <- also fixes 2.5
  report:              added files whose checksum equals a present track = duplicates

last step of cleanUpScan():
  for each present track without a checksum of the current version:
      hash it, store in batches of 100               (F: progress + cancel)
  if not cancelled: settings mixxx.audio_digest.existing_tracks_version = current version,
                                    mixxx.audio_digest.last_complete_scan_at = now
```

The candidate query, tested against the real schema. `EXPLAIN QUERY PLAN`
shows it uses the new index:

```sql
SELECT old_lib.id, old_loc.location, new_lib.id, new_loc.id, new_loc.location
  FROM track_locations AS old_loc
  JOIN library AS old_lib ON old_lib.location = old_loc.id
  JOIN track_locations AS new_loc
       ON new_loc.audio_digest = old_loc.audio_digest
      AND new_loc.audio_digest_version = old_loc.audio_digest_version
  JOIN library AS new_lib ON new_lib.location = new_loc.id
 WHERE old_loc.fs_deleted = 1
   AND new_loc.fs_deleted = 0
   AND new_loc.location IN (/* files added in this scan */);
```

Implementation pitfalls to settle in review:

- **Don't hash inside the long cleanup transaction.** `cleanUpScan()` holds one
  transaction (`libraryscanner.cpp:345`). Hashing many files inside it would
  block other writers for minutes. Hash first, then open the transaction, or
  split it.
- **Reused locations** (section 2.5) must be excluded in both passes.
- **Only "added in this scan" files are candidates today.** If a scan is
  cancelled or crashes between adding and matching, the chance to re-link is
  lost. With exact checksums it becomes safe to also consider older tracks that
  are still "pristine" (no cues, beatgrid, plays, playlist or crate entries of
  their own). That would also cover the copy-then-delete workflow (step 3.1).

### 5.6 Duplicates

In phase 1, duplicates are only written to the log. Phase 2 adds a count to the
scan summary and a view to list them. A "merge" action (requested in the issue
thread) can come later. Duplicates UI should be coordinated with CMRT, which
plans its own.

### 5.7 What happens to metadata after re-linking

The re-linked track keeps everything stored in Mixxx's database. If the file was
also re-tagged, the existing "re-import metadata when the file is newer"
behaviour (`SoundSourceProxy::UpdateTrackFromSourceMode::Newer`, depending on
the user's sync settings) picks up the new tags on the next load. Otherwise the
user can use *Import metadata from file*. This should be documented and tested
explicitly.

### 5.8 User-visible behaviour per phase

**Phase 1: no UI changes, "always accept track moves"**

- Nothing changes unless Mixxx is started with `--enable-audio-hashing`
  (section 5.10).
- With that option, re-linking by checksum is on, and every match found is
  applied.
- The first full run (F, 5.4) starts at the first start with the option, in
  the scan's progress window, and continues at the next start if cancelled.
- Feedback uses what already exists. The scan summary already shows
  "%n moved track(s) detected" in both the legacy UI
  (`mixxxmainwindow.cpp:1286`) and the QML UI (`qmllibraryproxy.cpp:278`), and
  re-links by checksum simply add to that count.
- Every re-link (old path → new path) and every duplicate found is written to
  `mixxx.log`, so changes can be audited.
- The command-line option replaces the hidden `mixxx.cfg` key this plan
  suggested earlier. It needs no UI and no translations apart from its
  `--help` text.

**Phase 2: UI** (steps 2.1–2.7 in section 7)

- Preferences: a switch for re-linking by checksum. Turning it on starts the
  first full run, or asks first ("N tracks have no checksum yet. Compute now?
  About X min."). Only shown, and only takes effect, when Mixxx was started
  with `--enable-audio-hashing` (section 5.10).
- Scan summary: "N tracks re-linked (M by audio checksum), K duplicates found".
- A clearer progress text during the first full run ("Computing checksums: N of M").
- Optional "review re-links before applying them" instead of always accepting.
- A duplicates view.
- "Find missing tracks in a folder…" in *Missing Tracks*.
- Later: merging duplicates.

### 5.9 Renaming and moving files while Mixxx is running

**Short answer: yes, that's fine, and the next rescan detects the renames and
moves just as if Mixxx had been closed.** There's one gap, for a track that is
loaded in a deck at the time. Step 1.4 fixes it.

Verified in the code (commit `c639375e5b`):

- **Mixxx doesn't watch the library folders.** No `QFileSystemWatcher` or
  similar is used for the library. So renaming a file has no effect until the
  next scan: *Library → Rescan Library*, `--rescan-library`, or "Rescan on
  startup" (`kRescanOnStartupConfigKey`).
- **A scan only compares the disk with the database.** It doesn't matter
  whether a file was renamed before Mixxx started or while it was running. The
  scan marks the old path missing, adds the new path, and then
  `detectMovedTracks()` re-links it (section 5.5). A renamed file changes its
  folder's listing hash, so the folder is always rescanned.
- **Checksums are stored per location in the database**, not in memory. A
  checksum computed before the rename is used by the next scan whether or not
  Mixxx was restarted in between.

Cases to know about:

| Situation | What happens | Notes |
|---|---|---|
| File not loaded in any deck, renamed or moved, then rescan | **Re-linked** by checksum | Same as with Mixxx closed |
| Track **loaded in a deck** (or still cached in memory) when its file is renamed, then rescan | The **database is re-linked correctly**. Playback continues on Linux and macOS, because the open file stays readable after a rename. But the in-memory `Track` object keeps the **old path** until it is unloaded and evicted from `GlobalTrackCache` | Pre-existing: today's file-name re-links have the same gap. See "Gap" below |
| Same, on **Windows** | Windows usually refuses to rename or move a file that another program has open, and Mixxx keeps a loaded deck's file open. So the tagger or file manager reports an error | Not verified on Windows. Eject the deck first |
| Rename happens **during a scan** | The file may be seen at neither path or at both | Neither: the next scan re-links it. Both: logged as a duplicate, and the *next* scan does **not** re-link it, because only files added in the current scan are candidates. Phase 3 step 3.1 ("pristine" tracks) covers this. In practice, wait for a running scan to finish |
| Rename happens **while the first full run (F) is hashing that file** | Linux/macOS: the open file is hashed to the end and stored for the old location, which is correct because the content is the same. If the file is gone before it's opened, it gets no checksum (stored as "can't be computed"), and the next scan finds it missing. Windows: the rename fails, as above | Same as renaming during any scan: wait for it to finish |
| File renamed **before its checksum was computed** (the first full run was cancelled before reaching it) | Not re-linked by checksum. Today's file-name + duration pass still applies | Let the first full run complete before renaming files |
| A scan runs **without** `--enable-audio-hashing` after the rename | Handled as today. That chance to re-link by checksum is lost, because the renamed file is no longer "new" at the next scan | See 5.10 |

**Gap: a loaded track keeps its old path in memory.** A scan re-link currently
only emits `tracksRelocated`. That signal updates the library views
(`TrackDAO::slotDatabaseTracksRelocated()`) and external collections
(`TrackCollectionManager::afterTracksRelocated()`). It does **not** update
`Track` objects that are already in memory. Only the manual root-folder
*Relink* does that, through `GlobalTrackCacheLocker().relocateCachedTracks()`
(`trackcollection.cpp:222`). What this means for a track loaded in a deck:

- No data is lost. Saving the track updates the database by id and never
  writes the location (`TrackDAO::updateTrack()`).
- But if "write metadata to file tags" is on, tag changes made in Mixxx
  during that session are written to the old path, which fails
  (`TrackCollectionManager::saveTrack()` then just marks the track as not in
  sync). Anything else that uses the in-memory path is also out of date until
  the track is unloaded.
- **Fix (part of step 1.4):** after a scan that re-linked tracks, call
  `GlobalTrackCacheLocker().relocateCachedTracks(&trackDao)` in the main
  thread, as the manual *Relink* already does. It only relocates cached tracks
  whose old path no longer exists (`GlobalTrackCache::relocateTracks()`), so
  it's safe to call after every scan. This also fixes the same gap in today's
  file-name re-links.

**Recommendation for users:** renaming and moving files with Mixxx open is
fine. For the best results, eject the tracks from the decks first, don't
rename while a scan is running, and rescan afterwards.

### 5.10 Opt-in: the `--enable-audio-hashing` command-line option

**Decision:** the feature is only active when Mixxx is started with
`--enable-audio-hashing`. Without this option, Mixxx behaves exactly like a
build without the feature.

| | Without the option (default) | With `--enable-audio-hashing` |
|---|---|---|
| Schema revision (5.3) | **Not applied.** The database stays at revision 40 | Applied on first start |
| T1: hashing new files during a scan | Off | On |
| F: first full run of existing tracks | Off | At the first start, and every start until it has completed |
| Pass 1: re-linking by checksum | Off. Only today's file-name + duration pass runs | On |
| Duplicate logging | Off | On |
| Phase 2 preferences and UI | Hidden | Shown |

**Implementation** (part of step 1.2, so that everything after it can check
the option):

- `src/util/cmdlineargs.h/.cpp`: add the option the same way as
  `--enable-legacy-vumeter`, i.e. a `QCommandLineOption` with a translated
  description for `--help`, a `bool m_enableAudioHashing`, and a getter
  `getEnableAudioHashing()`.
- Read it once at startup (`CmdlineArgs::Instance()`), for example in
  `CoreServices`, and hand it to `TrackCollectionManager`, `LibraryScanner`
  and `TrackDAO`. Don't read the global in many places, so that
  tests can switch it per test case.
- **Keep the schema change behind the option too.** `MixxxDb::initDatabaseSchema()`
  already takes the target revision as a parameter. Pass 40 without the option
  and 41 with it, in `CoreServices` (`coreservices.cpp:829`) and in
  `preferences/upgrade.cpp:536`. Then a user who never passes the option never
  gets the schema change, and section 13's revert risk only affects people who
  opted in.
- **A database that was opened with the option and then without it** is at
  revision 41. A start without the option logs "newer and backwards compatible"
  (`SchemaManager` already handles this) and leaves the new columns alone. When
  today's re-link deletes an old location row, its checksum goes with it; the
  new location gets one from the next scan with the option (F). Nothing breaks
  and nothing is ever wrongly matched.
- **Log it.** At startup, log whether audio hashing is on, so bug reports show
  it.

**Consequences:**

- Use the option on **every** start. Renames that a scan without the option
  handles are handled as today, and the next scan with the option can't fix
  them (see the last row of the table in 5.9), except through steps 3.1 or 2.6.
- How to pass it: Linux, from a terminal or the `.desktop` file's `Exec=` line;
  Windows, in the shortcut's target; macOS,
  `open -a Mixxx --args --enable-audio-hashing`.
- Whether the option stays required, or later becomes a preference that is on
  by default, is for the maintainers to decide (section 10).

---

## 6. Validation done while writing this plan

No Mixxx build was possible on the planning machine (no CMake, Qt or FFmpeg).
Instead, a throw-away Python prototype of the hashing rules, SQL tests against
the real schema, and code reading were used. Results:

- **The test data already contains natural proof.** The four small MP3s
  `all.mp3`, `artist.mp3`, `empty.mp3` and `TOAL_TPE2.mp3` in
  `src/test/id3-test-data/` hold the same audio with different tags, and got
  **identical** checksums. So did `cover-test-…-jpg.mp3` and `…-png.mp3`, which
  differ only in embedded cover art. The VBR re-encode got a **different**
  checksum, which is correct because it is different audio data.
- **47 of 47 simulated tag edits left the checksum unchanged**, while the
  whole-file MD5 changed every time. The edits covered all 10 container types:
  - MP3: new, huge (500 KB) or removed ID3v2; ID3v1 and APEv2 added.
  - FLAC: comments rewritten, blocks reordered or removed, padding, stray ID3.
  - MP4/M4A: `moov` grown by 100 KB with chunk offsets rewritten, title edited
    in place, `free` box appended.
  - Ogg Vorbis/Opus: comment +200 KB, re-paginated and renumbered.
  - WAV/AIFF: tag chunks added, reordered or removed.
  - CAF: `info` chunk added. WMA: header grown. WavPack: APEv2 replaced.
- **A 1-byte change inside the audio changed the checksum in 21 of 21 files.**
- **Ogg shows why page-level hashing would fail.** After re-pagination, the
  bytes of *every* audio page changed (sequence numbers and CRCs), while the
  packets did not. That is why Ogg is hashed per packet.
- **SQL:**
  - A database was built from `res/schema.xml` revisions 1–40, and the proposed
    migration was applied twice. The second application only produced the
    ignorable "duplicate column" error.
  - The matching query found the renamed, moved and re-tagged file, flagged a
    copied file as a duplicate, and returned two candidates for a track with
    two identical copies (the case that needs the tie-break rule).
  - After re-linking, the track kept its id, title and cue.
- **Bug in section 2.5:** reproduced by replaying the existing SQL.
- **Phase 1 needs no UI change:** confirmed that the existing scan summary
  already reports moved tracks in both UIs (section 5.8).
- **Test infrastructure:** the existing `LibraryTest` fixture provides a real
  database, `TrackDAO` and the audio decoders, so most new tests fit existing
  patterns. There is **no end-to-end scan test** yet: `libraryscannertest.cpp`
  only tests the scanner's state machine (section 8).
- **Caveats:** the prototype is not the C++ implementation. It differs from the
  table in 5.1 in two places that tag editors don't touch: it skipped the MP3
  info frame, and hashed only `data`/`SSND`. The C++ version must be
  cross-checked against reference checksums (step 1.1). It has not been run on
  a real library yet.

---

## 7. Implementation: phases, steps and effort

Each step is meant to be one small PR with its own tests. Per
[AGENTS.md](AGENTS.md), every PR must be submitted by a human, tested on a real
DJ setup first, and AI-written text in it must carry the AI disclaimer.

**How to read the estimates:**

- They assume a contributor who already knows C++/Qt and the Mixxx code, and
  has a working build. For someone new to the codebase, multiply by 2–3.
- They do **not** include waiting for review, which in a volunteer project
  often takes longer than the work itself (weeks per PR is normal).
- Sizes are rough new or changed lines of code, plus test code.
- Complexity: **Low** = straightforward, local change. **Medium** = needs care,
  several moving parts. **High** = concurrency, data-loss risk or broad design
  decisions.

### 7.1 Overview

| Step | What | Size (code + tests) | Complexity | Effort | Main risk |
|---|---|---|---|---|---|
| **Phase 1: no UI, always accept moves** | | | | **~2–4 weeks** | |
| 1.0 | Fix the "taken over" re-link bug (2.5) | ~20 + ~60 | Low | 0.5–1 day | None worth noting |
| 1.1 | Audio checksum component | ~600 + ~400 | Medium | 4–7 days | Crash or hang on malformed files |
| 1.2 | Schema revision + DAO helpers + `--enable-audio-hashing` option | ~200 + ~140 | Low | 1.5–2.5 days | Revision number clash with CMRT |
| 1.3 | First full run: hash existing tracks in a scan, forced at startup until done | ~90 + ~20 | Low–Medium | 1–2 days | A long first scan on slow disks |
| 1.4 | Re-link by checksum at the end of a scan (T1 + pass 1), and update tracks loaded in decks | ~270 + ~450 | Medium | 4.5–6.5 days (+2–3 for an end-to-end test) | Data loss if relocation or transactions go wrong |
| **Phase 2: UI** | | | | **~1–8 weeks** (by scope) | |
| 2.1 | Preferences switches | ~150 | Low | 1–2 days | — |
| 2.2 | Detailed scan summary (both UIs) | ~50 + translations | Low | 0.5–1 day | — |
| 2.3 | Progress text for the first full run | ~50 + translations | Low | 0.5–1 day | — |
| 2.4 | Review re-links before applying | ~500 | Medium–High | 5–8 days | Changes the scan workflow |
| 2.5 | Duplicates view | ~400–600 | Medium–High | 4–7 days | Overlap with CMRT's UI |
| 2.6 | "Find missing tracks in a folder…" | ~300–400 | Medium | 3–5 days | Long-running hashing from the UI |
| 2.7 | Merge duplicates | ~600+ | High | 1–2+ weeks | Merging rules for cues/beatgrids/history |
| **Phase 3: optional non-UI extras** | | | | **~1–2 weeks** | |
| 3.1 | Also re-link to "pristine" older tracks | ~150 + ~150 | Medium | 2–4 days | Deciding what counts as "pristine" |
| 3.2 | FLAC: also match on its stored PCM MD5 | ~80 + ~80 | Low–Medium | 1–2 days | Two kinds of identity to keep apart |
| 3.3 | Refresh the checksum when the audio changed | ~150 + ~100 | Medium | 2–3 days | Extra I/O |

The first three UI steps (2.1–2.3, about one week) cover the basics. Steps
2.4–2.7 are each worth deciding on separately.

### 7.2 Phase 1: no UI changes, "always accept track moves"

At the end of phase 1 the feature works: renamed, moved and re-tagged files are
re-linked automatically, and nothing in the UI changes except that the existing
"moved tracks" count gets higher.

#### Step 1.0: fix the "taken over" re-link bug

- **What:** in `TrackDAO::detectMovedTracks()`, keep a set of new location ids
  already used and skip them.
- **Files:** `src/library/dao/trackdao.cpp`, `src/test/trackdao_test.cpp`.
- **Test:** two missing tracks with the same name and duration, and one new file.
  Exactly one track is re-linked, the other stays missing, and no other library
  row is deleted.
- **Effort:** 0.5–1 day. Low complexity.
- **Why first:** it's independent, makes the later steps safer, and is a good
  first contribution for getting to know the build, tests and review process.

#### Step 1.1: compute the audio checksum (no behaviour change)

- **New files** (location up to the reviewers, e.g. `src/sources/` since it
  handles file formats): `audiodigest.h/.cpp` and `src/test/audiodigest_test.cpp`.
  Both need adding to `CMakeLists.txt`.
- **API sketch:**
  ```cpp
  namespace mixxx {
  constexpr int kAudioDigestVersion = 1;
  // MD5 over the encoded audio data only (rules: PLAN.md section 5.1).
  // Returns std::nullopt for unsupported, unreadable or corrupt files.
  // Thread-safe; no database access; reads the file in 1 MiB chunks.
  std::optional<QByteArray> computeAudioDigest(
          const QString& filePath,
          const std::atomic<bool>* pCancel = nullptr);
  } // namespace mixxx
  ```
- Pure byte parsing with `QFile` and `QCryptographicHash`, so no new
  dependencies. TagLib could find tag offsets for some formats, but has no
  common API for all of them.
- **Effort:** 4–7 days, medium complexity. This is the largest Phase 1 step by
  code size. It needs ten small parsers (MPEG frame sync, tag stripping, FLAC,
  MP4 boxes, Ogg pages and packets, RIFF/AIFF, CAF, ASF, modules).
  - Each one is simple, but all of them must be defensive against corrupt
    files: bounds checks, no endless loops, cancellation.
  - The Python prototype used for this plan covers the same ground in about 400
    lines. It produced the reference values in the tests, but is not part of
    the branch, so that reviewers don't have to maintain a second
    implementation.
- **Tests:**
  - Every file in `src/test/id3-test-data/` gets a checksum, equal to stored
    reference values produced by an independent implementation.
  - The natural "same audio, different tags" pairs listed in section 6 are equal.
  - Write changed tags with **Mixxx's own tag writer** to a temp copy: the
    checksum is unchanged. This also covers Ogg re-pagination.
  - Flip one audio byte: the checksum changes. Truncated, empty or unknown
    files: no crash, and no checksum or a deterministic result.

#### Step 1.2: schema and DAO (no behaviour change)

- **Files:**
  - `res/schema.xml` (new revision, 5.3) and `src/database/mixxxdb.cpp`.
  - `src/library/dao/trackschema.h`: column name constants.
  - `TrackDAO`: small helpers such as `setAudioDigest(locationId, digest, version)`,
    `hasMissingTracksWithAudioDigest()`, and the next batch of locations without
    a checksum.
  - `src/util/cmdlineargs.h/.cpp`: the `--enable-audio-hashing` option, and
    passing the schema revision (40 or 41) to `MixxxDb::initDatabaseSchema()`
    depending on it (section 5.10).
- **Effort:** 1.5–2.5 days. Low complexity, but schema changes get careful
  review. The revision number has to be agreed with the CMRT work (41–43 are
  claimed).
- **Tests:** the migration from 40 and re-applying it
  (`src/test/schemamanager_test.cpp`); storing and loading in `trackdao_test.cpp`;
  without the option the database stays at revision 40.
- **Manual check:** a database upgraded by this build still opens in the
  previous Mixxx release.

#### Step 1.3: the first full run (F): hash the existing tracks

Done after 1.4, which already hashes new files (T1). Design and rejected
alternatives: section 5.4.

- **Files:**
  - `src/library/scanner/libraryscanner.cpp`:
    `computeAudioDigestsOfExistingTracks()`, the last step of `cleanUpScan()`.
    It hashes every present track without a checksum of the current version,
    in batches of 100 per transaction, checks Cancel between files, adds the
    count to the progress bar, and sets the flag when it completes.
  - `src/library/dao/trackdao.cpp`: `countTrackLocationsWithoutAudioDigest()`,
    and `get/setAudioDigestVersionOfExistingTracks()` and
    `getLastCompleteAudioDigestScanTime()` for the flag and its time in the
    database's `settings` table.
  - `src/coreservices.cpp`: start a scan at startup while the flag is lower
    than `kAudioDigestVersion`.
- **Effort:** 1–2 days. Low–medium complexity: it reuses the T1 loop and the
  scanner's thread, progress window and Cancel.
- **Tests:** the count helper and the flag in `trackdao_test.cpp`. The scanner
  part needs the real-scan test of open question 12.
- **Check by hand:** first start with the option starts a scan that hashes
  every track; Mixxx stays usable; Cancel stops it and the next start carries
  on; once done, a restart doesn't start a scan; a file dragged into a deck
  gets its checksum at the next scan.

#### Step 1.4: re-link by checksum (the user-visible result)

- **Files:**
  - `src/library/scanner/libraryscanner.cpp`: T1 hashing in `cleanUpScan()`,
    outside the long transaction.
  - `src/library/dao/trackdao.cpp`: pass 1 in `detectMovedTracks()`, always
    applied in phase 1 when `--enable-audio-hashing` is given.
  - Log lines for re-links and duplicates.
  - After a scan that re-linked tracks, call
    `GlobalTrackCacheLocker().relocateCachedTracks()` in the main thread, so
    tracks loaded in decks get their new path (section 5.9). This also applies
    to today's file-name re-links, so it could be its own small PR.
  - `src/test/trackdao_test.cpp`.
- **Effort:** 4–6 days, medium complexity. This is the code that can lose user
  data if it is wrong, so it deserves the most careful review. An end-to-end
  scan test (section 8) adds 2–3 days and is strongly recommended.
- **Tests:** set checksums directly in the database, the way the existing
  `detectMovedTracks` test sets `fs_deleted`. Cover:
  - renamed + moved + re-tagged → re-linked;
  - duplicate → not re-linked, but logged;
  - no checksum → falls back to file name;
  - two identical candidates → deterministic choice;
  - version mismatch → no match;
  - library root folder unavailable → no re-link;
  - without `--enable-audio-hashing` → no hashing and no pass 1, exactly as today;
  - a track held in memory (as if loaded in a deck) whose file is renamed →
    after the rescan its `Track` object has the new path.

### 7.3 Phase 2: UI changes

These steps only add UI on top of a working phase 1. Each can be decided and
merged separately. Note that Mixxx has two UIs (the legacy widgets and the QML
UI), and summary messages exist in both.

| Step | Change | Where (likely) | Notes |
|---|---|---|---|
| 2.1 | Preferences → Library: "Re-link renamed and moved files using an audio checksum". Turning it on starts the first full run, or asks first | `src/preferences/dialog/dlgpreflibrary.*` | Only shown when started with `--enable-audio-hashing` (5.10) |
| 2.2 | Scan summary: "N tracks re-linked (M by audio checksum), K duplicates found" | `mixxxmainwindow.cpp:1273–1290`, `qmllibraryproxy.cpp:268–280`, `LibraryScanResultSummary` | New strings need translation |
| 2.3 | Progress text in the scan window during the first full run: "Computing checksums: N of M" | `src/library/scanner/libraryscannerdlg.*` | Optional; phase 1 has the progress bar and the log |
| 2.4 | Option to **review re-links before they are applied**: a list of old → new paths with accept/reject | Scanner, plus a new dialog | Requires storing proposed re-links and applying them later, instead of inside the scan |
| 2.5 | Duplicates view: groups of tracks with identical audio | New sidebar item or a search filter | Coordinate with CMRT's planned duplicates UI |
| 2.6 | *Missing Tracks* → "Find in folder…": hash a chosen folder and re-link matches | `src/library/missing_hidden/` | This is the manual re-link the maintainers asked for in PR #14507; covers files moved outside library folders |
| 2.7 | Merge duplicates: move playlist, crate and history entries to one track, and choose which cues/beatgrid to keep | New | Highest risk; needs its own design discussion |

### 7.4 Phase 3: optional non-UI extras

- **3.1** Also re-link to tracks added in *earlier* scans if they are still
  "pristine" (see 5.5). Covers copy-then-delete and cancelled scans.
- **3.2** FLAC files store an MD5 of their *decoded* audio in their header. Using
  it as a second identity would survive re-compression at a different FLAC
  level.
- **3.3** Recompute the checksum when Mixxx notices the file changed. This keeps
  checksums fresh after in-place audio edits, and can warn about corrupted
  files.

---

## 8. Testing: what automated tests can and cannot cover

**Short answer: not fully, but the important part fully.** The logic that
decides *what gets re-linked* can be covered completely by automated tests. What
depends on the world outside the code cannot be: files written by third-party
tag editors, disk speed during live playback, and platform-specific decoders.
Those need the manual test plan in 8.2, which AGENTS.md requires before any PR
anyway.

### 8.1 Coverage by area

| Area | Automated test | Automated coverage | Still needs manual checking |
|---|---|---|---|
| Checksum rules per format (1.1) | Unit tests over the 21 test files, crafted tag edits, Mixxx's own tag writer, stored reference values | **Full** for the formats and edit types in the fixtures | Files produced by third-party tools (Picard/mutagen, Mp3tag, MusicBee, foobar2000, iTunes, shop downloads). Samples can be added to the fixtures over time. |
| Robustness against corrupt files (1.1) | Unit tests with truncated and garbage files; ideally a fuzz test | **High** (fuzzing finds most crashes) | — |
| Schema migration (1.2) | `schemamanager_test`: upgrade and re-apply | **Full** | Opening the upgraded database once with the previous release |
| Database helpers (1.2) | `trackdao_test` | **Full** | — |
| Matching rules (1.0, 1.4): both passes, tie-breaks, duplicates, unavailable folders, the 2.5 bug | `trackdao_test`, with checksums written straight into the database | **Full** | — |
| Scanner wiring (1.4): T1 hashing at scan end, transaction handling, cancel | Only with a **new end-to-end scan test**: copy test files into a temp library folder, scan, add a cue, rename and re-tag a file on disk, rescan, check the same track id and cue. Recommended as part of 1.4. | **Most of it**, if that test is added; **none** without it | Very large libraries; cancelling mid-scan |
| First full run (1.3) | `trackdao_test` for selecting and counting; the scanner part only with the real-scan test (question 12) | **Selection yes; scanner wiring no** | A long first run on a hard disk or USB stick; cancelling and restarting; quitting Mixxx while hashing |
| Cues still in the right place after re-linking | Indirect: same checksum means same audio bytes, so same decoding | **Logically covered** | A listening check on a real DJ setup |
| Platform decoders (MP4 `elst`/`iTunSMPB`; CoreAudio; Media Foundation) | CI runs the tests on Linux, macOS and Windows, but no test compares decoder offsets against container metadata | **Partial** | Must be investigated per platform (open question 6) |
| UI (phase 2) | Little; some model-level tests are possible | **Low** | Manual |

Two optional additions would raise coverage further:

- a benchmark of `computeAudioDigest` (Mixxx already has a `BUILD_BENCH`
  option);
- a small set of sample files tagged by popular third-party tools, added to
  `src/test/id3-test-data/`.

### 8.2 Manual test plan (real DJ setup)

1. Back up `mixxxdb.sqlite` (see the "Testing" page of the Mixxx wiki). Use a
   test library.
2. Prepare about 20 tracks across mp3, flac, m4a, ogg and wav. Set hotcues and
   loops, edit beatgrids, add the tracks to a playlist and a crate, and play
   some so they appear in history.
3. Start the test build with `--enable-audio-hashing` (and on every later
   start). Let the first full run (step 1.3) complete, then close Mixxx.
4. With a real tagger (Picard, Kid3, MusicBee or Mp3tag), rename the files using
   a naming pattern, move them into new folders, edit tags and add large cover
   art. Also rename a folder with many files.
5. Start Mixxx and rescan. Expect:
   - all tracks re-linked, with *Missing Tracks* empty and no duplicates;
   - hotcues, loops and beatgrid intact **and audibly in the same place**;
   - playlist, crate and history intact;
   - the "moved tracks" count in the summary matching (phase 1), and the re-links
     listed in `mixxx.log`.
6. Copy, rather than move, some files and rescan. Expect: duplicates logged
   (later: reported in the UI), nothing re-linked.
7. Unplug an external library drive and rescan. Expect: nothing re-linked to
   other copies.
8. On a hard disk and a USB stick: start with the option on a library that has
   no checksums yet, cancel the first full run, restart and let it complete.
   Expect: it carries on where it stopped, Mixxx stays usable, and later
   starts don't start a scan. Then play a mix while a scan finds a few hundred
   new files. Expect no dropouts.
9. Open the upgraded database with the previous Mixxx release.
10. **Renames while Mixxx is running** (section 5.9). With Mixxx open, load one
    of the tracks into a deck and play it, and leave a few others unloaded.
    Rename and move all of them with a tagger, then rescan. Expect: all
    re-linked; playback of the loaded track continues (Linux and macOS); after
    the rescan the loaded track shows its new path, and tag edits made in
    Mixxx afterwards reach the renamed file. On Windows, expect the tagger to
    refuse renaming the loaded file.
11. **Without the option:** start the build without `--enable-audio-hashing` on
    a copy of a revision-40 database. Expect: the database stays at revision
    40, nothing is hashed, and renames behave exactly as in the release.

---

## 9. Edge cases and limitations

| Case | Behaviour |
|---|---|
| Audio changed in place (mp3gain/aacgain, re-encode, trim, normalise, FLAC re-compression) | No checksum match, so today's heuristics apply. Never a wrong match. |
| Audio changed in place *after* the checksum was stored | Stale checksum, so that file can't be re-linked by checksum later (fallback applies). Never a wrong match. Step 3.3 can refresh it. |
| A tool adds, removes or rewrites the MP3 info frame | Checksum changes, so no re-link by checksum. This is intended (section 5.1). |
| File picked up by a scan while still being copied | Hashed as it is at that moment, so the checksum may not match the finished file. A later rename of that file isn't re-linked by checksum. Never a wrong match. Step 3.3 would refresh it. |
| Several files with identical audio | Deterministic choice, and duplicates logged. |
| Unplugged drive or network share | Tracks under an unavailable library root are not re-linked. |
| Files moved outside library folders | Not found automatically (step 2.6: manual folder search). |
| Library moved to another OS (path formats differ) | Use the existing *Relink* for root folders. Checksums are platform independent. |
| Stem files (`.stem.mp4`) | All streams in `mdat` are hashed. Fine. |
| Mixxx writing tags itself ("write metadata to files") | Must not change checksums. Covered by a step 1.1 test. |
| MP4 gapless and edit-list metadata | Open point (5.1, 10). |
| Files renamed or moved while Mixxx is running | Re-linked at the next rescan, as if Mixxx had been closed. A track loaded in a deck gets its new path in memory too (step 1.4). Details in 5.9. |
| Files renamed during a scan | May be seen at both paths and logged as a duplicate, and then not re-linked later (step 3.1 would cover it). Wait for a scan to finish. |
| Mixxx started without `--enable-audio-hashing` | Exactly today's behaviour. Renames handled by such a run can't be re-linked by checksum later. |
| Hashing rules need a fix later | Bump `audio_digest_version`. The next start runs a new first full run (F) that re-hashes the present files; missing files keep the old version and only match old-version checksums. Keep version bumps rare. |

---

## 10. Open questions for the maintainers

1. **Algorithm:** MD5 (decided; BLAKE2b-256 as the fallback if MD5 is rejected).
2. **Storage:** columns on `track_locations` (recommended) or a separate table?
3. **Schema revision number** relative to the CMRT PRs (41–43), and which lands
   first.
4. **Phase 1 behaviour:** is "always accept track moves" with no UI acceptable
   for a first release, given that the feature is opt-in through
   `--enable-audio-hashing` (5.10)?
5. **First full run:** is it OK to start a scan at startup that hashes the
   whole library once (cancellable, carries on at the next start), given
   that the user opted in? Or should phase 2 ask first (5.8)?
6. **MP4 timing:** do CoreAudio or Media Foundation use `elst` or `iTunSMPB`? If
   yes, include the audio track's `elst` in the checksum.
7. **Order of passes**, together with PR #14507: checksum → file name + duration
   → title + duration?
8. **Duplicates UI and merging:** shared with CMRT?
9. **Candidate scope:** only files added in this scan, or also "pristine" older
   tracks (step 3.1)?
10. **The command-line option:** is the name `--enable-audio-hashing` fine? Is
    it OK to keep the schema revision behind it, i.e. to pass the revision to
    `MixxxDb::initDatabaseSchema()` depending on the option? When, if ever,
    should the option be dropped and the feature become a preference?
11. **One track, several files:** should files with identical audio share one
    track's data (cues, beatgrid, playlist, crate and history entries) instead
    of each being a separate track? Today `library.location` points at exactly
    one `track_locations` row, so a track has exactly one path (2.1). Sharing
    would need a many-to-one link (e.g. `track_locations.track_id`) and
    decisions about which copy plays, which copy's tags are shown, and what
    happens when only one copy is deleted. That changes how Mixxx identifies a
    track, which this plan avoids (4). Related to merging duplicates (step 2.7)
    and to CMRT's grouping of identical masterings.
12. **A test that runs a real library scan:** would you accept one? Mixxx has
    none today (`libraryscannertest.cpp` only checks the scanner's states), so
    the 1.4 tests stop at the DAO level, with checksums written straight into
    the database. Hashing during the scan (T1) and updating tracks held in
    memory are only tested by hand. The test would copy files into a temporary
    library folder, scan, add a cue, rename and re-tag a file, rescan, and
    check that the track kept its id and cue (8). It needs new test
    infrastructure: running the scanner thread and waiting for the scan to
    finish.

---

## 11. How to move this forward

1. **Discuss before coding** (this is the human's part). Post a short design
   summary on #16754 or the Mixxx Zulip, using sections 1, 3.1, 5.1–5.4,
   5.8–5.10 and 6, and ask for decisions on section 10. Tag the people
   already involved: the author of PR #14507, the library maintainers, and the
   CMRT mentor.
2. **Report the bug in 2.5** after confirming it with the C++ regression test.
   Per AGENTS.md, issues must be opened by a human.
3. **Find an implementer for the C++ parts**, or pair with one. The author of
   PR #14507 is a natural candidate. AI-assisted coding is allowed by
   AGENTS.md if a human drives, reviews and tests on a real DJ setup, and
   AI-written text carries the disclaimer.
4. **Build environment:** see `CONTRIBUTING.md`; on Debian/Ubuntu run
   `tools/debian_buildenv.sh setup`. Then build and run the tests with
   `ctest` or the `mixxx-test` binary. Work on feature branches in your fork
   (`origin`) and keep `main` in sync with `upstream`.
5. **Work order:** phase 1 (1.0 → 1.1 → 1.2 → 1.3 → 1.4), then the phase 2 UI
   steps that are wanted, then phase 3 extras. 1.4 was done before 1.3:
   without 1.3 it only re-links files that were added to the library after
   Mixxx was first started with `--enable-audio-hashing`.

---

## 12. Performance: measurements and estimates

### 12.1 Per new file: today vs. this plan

**Today**, a single scanner thread handles each new file
(`kScannerThreadPoolSize = 1`, `libraryscanner.cpp:25`). For each file it:

1. reads the tags with TagLib;
2. **decodes the embedded cover**, scales it to 1 pixel (for the background
   colour), and computes a **SHA-256 over the decoded pixels**. That is 4 MB
   for a 1000×1000 cover (`soundsourceproxy.cpp:697–720`,
   `coverinfoguesser.cpp:189–194`, `imageutils.cpp:13–37`);
3. inserts a database row.

Only a few percent of the audio file is read.

**The plan adds:**

- **Hashing every new file:** one full read each, during the scan that finds
  it.

### 12.2 Measured on the planning machine

The machine is a VM with 6 cores of an Intel i9-9880H (no SHA CPU
instructions) and an SSD-backed virtual disk. Results vary by about ±25%
between runs.

| What | Result |
|---|---|
| Hashing, portable C (like Qt's code): BLAKE2b / MD5 / SHA-1 / SHA-256 | ~700–740 / ~530–590 / ~290 / ~200–220 MB/s |
| Hashing, OpenSSL: BLAKE2b / MD5 / SHA-1 / SHA-256 | ~650 / ~700 / ~970 / ~450 MB/s; SHA-256 with 4 threads ~1450 MB/s |
| Disk read, not cached / cached | ~330–450 MB/s / ~10,000 MB/s |
| Today's tag reads, simulated (2 small cold reads) | ~2 ms per file |
| Today's cover work: decode + 1-pixel scale + SHA-256 of pixels, for 1000² / 1400² / 3000² JPEG covers | ~14–23 / ~27–46 / ~135–220 ms per file |
| Plan: full checksum of an 8.7 MB MP3 (prototype, cached) | 19 ms |

How these were measured:

- **Cover decoding** used Pillow (libjpeg-turbo) as a stand-in for Qt.
- **Portable C** speeds come from coreutils `b2sum` (the same reference
  BLAKE2b code Qt bundles), BusyBox and Perl's C modules.
- **Not measured**, because Mixxx can't be built here: TagLib parsing and the
  database insert. They are estimated at 2–5 ms per file.

Today's scan already spends more CPU hashing cover pixels than the plan spends
hashing the audio. A 1000² cover takes ~18 ms of SHA-256; an 8 MB MP3 takes
~14 ms of MD5.

### 12.3 Today: a scan that finds 2000 new MP3s (estimate)

The estimate assumes MP3s averaging 8 MB, each with a 1000–1400 px embedded
cover.

| Storage | Per file | 2000 files |
|---|---|---|
| SSD | ~20–50 ms | **~40–100 s** |
| Hard disk (+3 seeks) | ~50–80 ms | ~1.5–3 min |
| USB 2 stick | ~30–60 ms | ~1–2 min |

### 12.4 Extra time for those 2000 new files

Every new file is read and hashed once, during the scan that finds it. One
thread, MD5 (~560 MB/s with Qt-like code):

| Storage | 2000 MP3s (16 GB) | 2000 FLACs (60 GB) | MP3: vs. today's scan |
|---|---|---|---|
| NVMe SSD (hash-bound) | ~30 s | ~2 min | +30–75% |
| SATA SSD (~350–500 MB/s) | ~35–45 s | ~2–3 min | +40–100% |
| Hard disk (~130 MB/s) | ~2 min | ~8 min | +70–130% |
| 1 Gbit/s network share | ~2.5 min | ~9 min | — |
| USB 2 (~30 MB/s) | ~9 min | ~35 min | +450–900% |

**This moves work rather than adding it.**
- Every file needs a checksum *before* it is renamed, or the rename can't be
  detected.
- Hashing a new file during the scan means no later run ever has to.
- If files were just copied or re-tagged, they are often still in the OS
  cache. Hashing is then faster than the table shows.

**Mitigations:**
- The scan shows progress and can be cancelled. Files left unhashed are picked
  up by the next scan (F, 5.4).

### 12.5 One-time first full run (F), 10 MB per track, MD5

| Storage | Per track | 20,000 tracks |
|---|---|---|
| NVMe SSD | ~18 ms | ~6 min |
| SATA SSD | ~20 ms | ~7 min |
| Hard disk | ~75 ms | ~25 min |
| USB 2 | ~330 ms | ~2 h |

This is the extra time of the first scan with the option. It runs in the
scanner's thread, so Mixxx stays usable, but on a hard disk or USB stick it
competes with track loading.

### 12.6 Decisions, and how to measure locally

- **MD5.**
- **Every new file is hashed during the scan**, so there is no pre-check, no
  extra column and no special case for Ogg.
- One hashing thread to start with, with progress and cancel.

To measure on Linux:

```sh
grep "Library scan finished after" ~/.mixxx/mixxx.log     # today's scan time
cd /path/to/2000/files && du -sh .
sync; echo 3 | sudo tee /proc/sys/vm/drop_caches          # empty the OS cache
time find . -type f -print0 | xargs -0 md5sum > /dev/null
```

`md5sum` may use OpenSSL, which is slightly faster than Qt's MD5.

---

## 13. Trying a test build safely, and reverting the database

The SQL in this section was tested on databases built from `res/schema.xml`,
not on a real Mixxx database.

### 13.1 What a test build changes

- **The feature's schema changes:**
  - two columns and an index in `track_locations`;
  - the schema version keys `mixxx.schema.version` and
    `mixxx.schema.last_used_version` in the database's `settings` table, and
    after the first full run `mixxx.audio_digest.existing_tracks_version` and
    `mixxx.audio_digest.last_complete_scan_at`.
- **Unreleased schema changes from `main`:** revision 40 adds
  `library.tuning_frequency_hz`. **Mixxx 2.4–2.6 are at schema 39** (2.3 is at
  32).
- **Re-links:** these are the same kind of change today's moved-track detection
  makes, so they are harmless.
- **Anything else done while testing**, plus `mixxx.cfg`.
- **Only with `--enable-audio-hashing`:** the feature's schema change, hashing
  and re-links by checksum. Started without the option, the test build leaves
  the database at revision 40 (section 5.10). So the rest of this section only
  applies once the test build has been started with it.
- **Tags in music files**, if "Synchronize library track metadata from/to file
  tags" is on. Turn it off for testing.

**The released version keeps working.** The schema change is backwards
compatible (`min_compatible="3"`). The release logs "Current database schema
is newer at version 41 and backwards compatible with version 39" and ignores
the new columns.

**The risk is a later upgrade.** `SchemaManager` applies upgrades after
`mixxx.schema.last_used_version`. Suppose the test build was the last version
to open the database. A future official release that uses revision 41 for
something else (CMRT has claimed 41–43) would then **skip its own revision
41**. Switching to a rebased test build has the same problem. So before either
of those, restore a backup (13.3) or run the revert script (13.4).

### 13.2 Recommended: let the test build use a copy

| System | Settings folder |
|---|---|
| Linux | `~/.mixxx/` |
| Windows | `%LOCALAPPDATA%\Mixxx\` |
| macOS | `~/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/` (official builds) or `~/Library/Application Support/Mixxx/` |

```sh
cp -a ~/.mixxx ~/mixxx-test-profile          # quit Mixxx first
/path/to/test-build/mixxx --settings-path ~/mixxx-test-profile/
```

The real database is never touched. To revert, delete the copy.

- In the copy, turn off metadata sync to file tags.
- Run the rename tests (8.2) only on *copies* of tracks, in a test folder added
  to the test profile only.

### 13.3 Otherwise: back up first

```sh
cp -a ~/.mixxx ~/.mixxx-backup-$(date +%F)
```

To go back:

1. Quit Mixxx.
2. Put the backup in place.
3. Start the release.

Anything done while testing is lost.

### 13.4 Without a backup: revert by hand

Run this before installing a newer official version or a different test build.
It keeps tracks, cues, playlists and the re-links.

```sql
-- revert-audio-digest.sql: back to schema 39 (Mixxx 2.4.x-2.6.x)
BEGIN;
DROP INDEX IF EXISTS idx_track_locations_audio_digest;
ALTER TABLE track_locations DROP COLUMN audio_digest_version;
ALTER TABLE track_locations DROP COLUMN audio_digest;
ALTER TABLE library DROP COLUMN tuning_frequency_hz;  -- revision 40, from main
DELETE FROM settings WHERE name LIKE 'mixxx.audio\_digest.%' ESCAPE '\';
UPDATE settings SET value = '39'
 WHERE name IN ('mixxx.schema.version', 'mixxx.schema.last_used_version');
COMMIT;
VACUUM;
```

1. Quit Mixxx, and copy `mixxxdb.sqlite` anyway.
2. Run the script. It needs `sqlite3` 3.35 or newer (from 2021):
   ```sh
   sqlite3 -bail ~/.mixxx/mixxxdb.sqlite < revert-audio-digest.sql
   ```
   - With `-bail`, any error stops the script before `COMMIT`, so nothing
     changes.
   - "no such column" means that column is already gone. Remove that line and
     run the script again.
3. Check the result:
   ```sh
   sqlite3 ~/.mixxx/mixxxdb.sqlite \
     "SELECT name, value FROM settings WHERE name LIKE 'mixxx.schema.%'; PRAGMA integrity_check;"
   ```
   Expect 39, 39, 3 and `ok`. The release then logs "Database schema is
   up-to-date at version 39".
4. **Other base or release version:** drop the columns added by the revisions
   above your release's version, and set that version number instead.
5. **Windows:** use `sqlite3.exe` from sqlite.org, or DB Browser for SQLite
   (*Execute SQL*, then *Write Changes*).

**What was tested on synthetic databases**, for both target 39 and target 40:

- the schema afterwards was identical to a fresh database of that version;
- the rows were kept, and the integrity check passed;
- a later re-upgrade worked;
- a second run of the script failed without changing anything.

---

## Appendix: code map

As of commit `c639375e5b`:

| What | Where |
|---|---|
| Schema history; `track_locations` and `library` tables | `res/schema.xml` (lines 35–63; latest revision 40) |
| Required schema version | `src/database/mixxxdb.cpp:17` |
| Column name constants | `src/library/dao/trackschema.h` |
| Insert a location row | `src/library/dao/trackdao.cpp:568` (`insertTrackLocation`) |
| Add a new track | `src/library/dao/trackdao.cpp:730` / `:869` (`addTracksAddTrack` / `addTracksAddFile`) |
| Purge tracks | `src/library/dao/trackdao.cpp:1050` (`onPurgingTracks`) |
| Moved-track detection | `src/library/dao/trackdao.cpp:1860` (`detectMovedTracks`) |
| Update in-memory tracks after a re-link | `src/library/dao/trackdao.cpp:387`, `src/library/relocatedtrack.h`, `src/library/trackcollectionmanager.cpp:132` |
| Scan end, cleanup transaction | `src/library/scanner/libraryscanner.cpp:334`, `:345` |
| New file found during scan | `src/library/scanner/libraryscanner.cpp:683`, `importfilestask.cpp` |
| Scan summary incl. "moved track(s) detected" | `src/mixxxmainwindow.cpp:1273–1290`, `src/qml/qmllibraryproxy.cpp:268–280` |
| Directory listing hash (SHA-256) | `src/library/scanner/recursivescandirectorytask.cpp:49` |
| Cover art digest (SHA-256) | `src/util/imageutils.cpp:7` |
| Manual root folder relink | `src/library/dao/directorydao.cpp:211`; updates in-memory tracks at `src/library/trackcollection.cpp:222` |
| Relocating in-memory tracks | `src/track/globaltrackcache.cpp:315` (`relocateTracks`), `src/library/dao/trackdao.cpp:2294` (`relocateCachedTrack`) |
| Scan re-link signals (no in-memory relocation) | `src/library/trackcollectionmanager.cpp:131–150`, `:593` (`afterTracksRelocated`) |
| Command-line options (pattern: `--enable-legacy-vumeter`) | `src/util/cmdlineargs.cpp:244`, `:472`; `src/util/cmdlineargs.h` |
| Schema init with a target revision | `src/database/mixxxdb.cpp:74`; called at `src/coreservices.cpp:829`, `src/preferences/upgrade.cpp:536` |
| Rescan on startup / `--rescan-library` | `src/coreservices.cpp:679`, `src/library/library_prefs.cpp:16` |
| Hashing at scan end (T1, F) | `LibraryScanner::computeAudioDigestsOfAddedTracks()`, `computeAudioDigestsOfExistingTracks()` in `src/library/scanner/libraryscanner.cpp` |
| MP3: first frame always skipped (comment / code) | `src/sources/soundsourcemp3.cpp:265–273` / `:312–345`; commit `e7236a46cd` (PR #11168) |
| AAC fixed decoder delay | `src/sources/soundsourceffmpeg.cpp:46` |
| Metadata re-import modes | `src/sources/soundsourceproxy.h:131` |
| Existing test for moved tracks | `src/test/trackdao_test.cpp:14` |
| Library test fixture | `src/test/librarytest.h` |
| Test audio files | `src/test/id3-test-data/` |

> **AI-generated document — end.** Written autonomously by an AI agent (Claude);
> review before reuse.
