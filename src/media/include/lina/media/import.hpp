// SPDX-License-Identifier: GPL-3.0-or-later
//
// Importing an audio file into a project
// (docs/design/07-audio-clips-and-tempo-sync.md, "What an audio clip is" and
// "Importing and displaying audio"; docs/design/10 and 16, "Media").
//
// What the project gets is always a file in its media/ folder that the
// engine can map into memory, at the project's sample rate:
//   - an uncompressed WAV or AIFF file already at that rate is copied as it
//     is, byte for byte;
//   - anything else (FLAC, MP3, Ogg Vorbis, or WAV and AIFF at another rate)
//     is decoded and, where its rate differs, converted once with the best
//     converter the engine has, and stored as a WAV file of 32-bit floating
//     point samples named after the original ("loop.mp3" becomes
//     "media/loop-<hash>.wav").
// Either way the file is hashed while it is stored, and content that is in
// media/ already is found instead of stored twice (ProjectFolder). Importing
// the same file twice therefore yields the same media file: conversion is
// deterministic.
//
// Tempo stated in the file is read from the original: a WAV file's "acid"
// chunk (a count of beats, or a tempo) and an AIFF file's "basc" chunk (a
// count of beats). The other formats carry none that the decoders read.
//
// Everything here blocks and belongs on a worker (MediaService). Nothing
// throws: failures of the outside world are returned.
#ifndef LINA_MEDIA_IMPORT_HPP
#define LINA_MEDIA_IMPORT_HPP

#include "lina/format/project_folder.hpp"
#include "lina/model/source_tempo.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>

namespace lina::media {

enum class ImportProblem : std::uint8_t {
  // There is no file at the path.
  NotFound,
  // The file is not audio in a format LINA reads.
  Unsupported,
  // An uncompressed file that holds fewer frames than its header promises.
  // (Compressed files cut short or damaged decode to silence where the
  // decoder cannot go on.)
  Corrupt,
  // It holds no audio at all.
  Empty,
  // Its converted copy would not fit in a WAV file (4 GiB).
  TooLarge,
  // A file could not be read or written: the disk is full, a folder cannot
  // be written to, and so on.
  Disk,
  // Something LINA did not expect went wrong while importing or analysing
  // the file (running out of memory, for one); the message says what.
  Internal,
};

struct ImportFailure {
  ImportProblem problem{ImportProblem::Disk};
  std::string message;

  friend bool operator==(const ImportFailure &,
                         const ImportFailure &) = default;
};

// What an import put into the project.
struct ImportedAudio {
  // The file in media/, as a media reference needs it.
  format::ImportedMedia media;
  // The rate of the file in media/: always the project's.
  std::uint32_t sampleRate{0};
  std::int64_t frames{0};
  std::uint32_t channels{0};
  // The original's rate and format ("WAV file", "MP3 file", ...).
  std::uint32_t sourceSampleRate{0};
  std::string sourceFormat;
  // True when the file in media/ is a converted copy rather than the
  // original's bytes.
  bool converted{false};
  // Tempo stated in the original, if any.
  std::optional<model::FileTempo> fileTempo;
  // The original's name without its extension: a name for the clip.
  std::string name;

  friend bool operator==(const ImportedAudio &,
                         const ImportedAudio &) = default;
};

// The longest file the converter writes: what fits in a WAV file of 32-bit
// samples per channel, less its header.
inline constexpr std::uint64_t maxConvertedBytes = 0xFFFF'FFFFULL - 44;

// Imports `source` into `folder` for a project at `projectSampleRate`.
// Temporary files go to one scratch folder, cache/import.tmp, which is
// emptied first (what an import cut short left there) and removed again,
// also on failure. So one import at a time per project folder: MediaService
// runs its imports one after another on its one worker, and nothing else
// may import into the same folder meanwhile.
std::expected<ImportedAudio, ImportFailure>
importAudio(format::ProjectFolder &folder, const std::filesystem::path &source,
            std::uint32_t projectSampleRate);

} // namespace lina::media

#endif // LINA_MEDIA_IMPORT_HPP
