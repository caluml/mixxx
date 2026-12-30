#pragma once

#include <QByteArray>
#include <QString>
#include <atomic>
#include <optional>

namespace mixxx {

// > AI-generated text — start. Written by an AI agent (Claude); review before reuse.
// A checksum over the encoded audio data of a file: every byte that can
// affect the decoded audio or the position of samples, and none that tag
// editors write. It recognizes a file after it has been renamed, moved or
// re-tagged, and doesn't depend on a decoder.
//
// Never change which bytes are hashed for an already supported format without
// bumping kAudioDigestVersion: digests computed with different rules must
// never be compared.
// > AI-generated text — end.
constexpr int kAudioDigestVersion = 1;

/// Returns std::nullopt for unsupported, unreadable or corrupt files, and also
/// when canceled through pCancel.
std::optional<QByteArray> computeAudioDigest(
        const QString& filePath,
        const std::atomic<bool>* pCancel = nullptr);

} // namespace mixxx
