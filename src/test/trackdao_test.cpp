#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "database/mixxxdb.h"
#include "sources/audiodigest.h"
#include "test/librarytest.h"
#include "track/globaltrackcache.h"
#include "track/track.h"

using ::testing::UnorderedElementsAre;

class TrackDAOTest : public LibraryTest {
};


TEST_F(TrackDAOTest, detectMovedTracks) {
    TrackDAO& trackDAO = internalCollection()->getTrackDAO();

    QString filename = QStringLiteral("file.mp3");

    mixxx::FileInfo oldFile(QDir(QDir::tempPath() + QStringLiteral("/old/dir1")), filename);
    mixxx::FileInfo newFile(QDir(QDir::tempPath() + QStringLiteral("/new/dir1")), filename);
    mixxx::FileInfo otherFile(QDir(QDir::tempPath() + QStringLiteral("/new")), filename);

    TrackPointer pOldTrack = Track::newTemporary(mixxx::FileAccess(oldFile));
    TrackPointer pNewTrack = Track::newTemporary(mixxx::FileAccess(newFile));
    TrackPointer pOtherTrack = Track::newTemporary(mixxx::FileAccess(otherFile));

    // Arbitrary duration
    pOldTrack->setDuration(135);
    pNewTrack->setDuration(135.7);
    pOtherTrack->setDuration(135.7);

    TrackId oldId = internalCollection()->addTrack(pOldTrack, false);
    TrackId newId = internalCollection()->addTrack(pNewTrack, false);
    internalCollection()->addTrack(pOtherTrack, false);

    // Mark as missing
    QSqlQuery query(dbConnection());
    query.prepare("UPDATE track_locations SET fs_deleted=1 WHERE location=:location");
    query.bindValue(":location", oldFile.location());
    query.exec();

    QList<RelocatedTrack> relocatedTracks;
    QStringList addedTracks(newFile.location());
    bool cancel = false;
    trackDAO.detectMovedTracks(&relocatedTracks, addedTracks, &cancel);

    QSet<TrackId> updatedTrackIds;
    QSet<TrackId> removedTrackIds;
    for (const auto& relocatedTrack : std::as_const(relocatedTracks)) {
        updatedTrackIds.insert(relocatedTrack.updatedTrackRef().getId());
        removedTrackIds.insert(relocatedTrack.deletedTrackId());
    }

    EXPECT_THAT(updatedTrackIds, UnorderedElementsAre(oldId));
    EXPECT_THAT(removedTrackIds, UnorderedElementsAre(newId));

    QSet<QString> trackLocations = trackDAO.getAllTrackLocations();
    EXPECT_THAT(trackLocations, UnorderedElementsAre(newFile.location(), otherFile.location()));
}

TEST_F(TrackDAOTest, detectMovedTracksUsesEachAddedTrackOnlyOnce) {
    TrackDAO& trackDAO = internalCollection()->getTrackDAO();

    const QString filename = QStringLiteral("01 Intro.mp3");

    const mixxx::FileInfo missingFileA(
            QDir(QDir::tempPath() + QStringLiteral("/old/Album A")), filename);
    const mixxx::FileInfo missingFileB(
            QDir(QDir::tempPath() + QStringLiteral("/old/Album B")), filename);
    const mixxx::FileInfo addedFile(
            QDir(QDir::tempPath() + QStringLiteral("/new/Album A")), filename);

    TrackPointer pMissingTrackA = Track::newTemporary(mixxx::FileAccess(missingFileA));
    TrackPointer pMissingTrackB = Track::newTemporary(mixxx::FileAccess(missingFileB));
    TrackPointer pAddedTrack = Track::newTemporary(mixxx::FileAccess(addedFile));

    // Within the 1 second tolerance
    pMissingTrackA->setDuration(95);
    pMissingTrackB->setDuration(95.4);
    pAddedTrack->setDuration(95.2);

    const TrackId missingIdA = internalCollection()->addTrack(pMissingTrackA, false);
    const TrackId missingIdB = internalCollection()->addTrack(pMissingTrackB, false);
    const TrackId addedId = internalCollection()->addTrack(pAddedTrack, false);
    ASSERT_TRUE(missingIdA.isValid());
    ASSERT_TRUE(missingIdB.isValid());
    ASSERT_TRUE(addedId.isValid());

    QSqlQuery query(dbConnection());
    ASSERT_TRUE(query.prepare(
            "UPDATE track_locations SET fs_deleted=1 WHERE location=:location"));
    query.bindValue(":location", missingFileA.location());
    ASSERT_TRUE(query.exec());
    query.bindValue(":location", missingFileB.location());
    ASSERT_TRUE(query.exec());

    QList<RelocatedTrack> relocatedTracks;
    const QStringList addedTracks(addedFile.location());
    bool cancel = false;
    ASSERT_TRUE(trackDAO.detectMovedTracks(&relocatedTracks, addedTracks, &cancel));

    ASSERT_EQ(1, relocatedTracks.size());
    const TrackId relocatedId = relocatedTracks.first().updatedTrackRef().getId();
    EXPECT_THAT(relocatedId, ::testing::AnyOf(missingIdA, missingIdB));
    EXPECT_EQ(addedId, relocatedTracks.first().deletedTrackId());
    const TrackId stillMissingId = (relocatedId == missingIdA) ? missingIdB : missingIdA;
    const QString stillMissingLocation = (relocatedId == missingIdA)
            ? missingFileB.location()
            : missingFileA.location();

    ASSERT_TRUE(query.prepare("SELECT COUNT(*) FROM library WHERE id=:id"));
    for (const auto& trackId : {missingIdA, missingIdB}) {
        query.bindValue(":id", trackId.toVariant());
        ASSERT_TRUE(query.exec());
        ASSERT_TRUE(query.next());
        EXPECT_EQ(1, query.value(0).toInt())
                << "Library row of track" << trackId.toString().toStdString()
                << "has been deleted";
    }

    EXPECT_EQ(addedFile.location(), trackDAO.getTrackLocation(relocatedId));
    EXPECT_EQ(stillMissingLocation, trackDAO.getTrackLocation(stillMissingId));
    ASSERT_TRUE(query.prepare(
            "SELECT fs_deleted FROM track_locations WHERE location=:location"));
    query.bindValue(":location", stillMissingLocation);
    ASSERT_TRUE(query.exec());
    ASSERT_TRUE(query.next());
    EXPECT_EQ(1, query.value(0).toInt());

    EXPECT_THAT(trackDAO.getAllTrackLocations(),
            UnorderedElementsAre(addedFile.location(), stillMissingLocation));
}

// > AI-generated code — start. Written by an AI agent (Claude); review before reuse.
TEST_F(TrackDAOTest, audioDigestHelpers) {
    ASSERT_TRUE(MixxxDb::initDatabaseSchema(
            dbConnection(), MixxxDb::kAudioDigestSchemaVersion));

    TrackDAO& trackDAO = internalCollection()->getTrackDAO();
    const QDir dir(QDir::tempPath() + QStringLiteral("/audio_digest"));
    const mixxx::FileInfo fileA(dir, QStringLiteral("a.mp3"));
    const mixxx::FileInfo fileB(dir, QStringLiteral("b.mp3"));
    const mixxx::FileInfo missingFile(dir, QStringLiteral("missing.mp3"));
    for (const auto& fileInfo : {fileA, fileB, missingFile}) {
        TrackPointer pTrack = Track::newTemporary(mixxx::FileAccess(fileInfo));
        pTrack->setDuration(120);
        ASSERT_TRUE(internalCollection()->addTrack(pTrack, false).isValid());
    }

    QSqlQuery query(dbConnection());
    ASSERT_TRUE(query.prepare(
            "UPDATE track_locations SET fs_deleted=1 WHERE location=:location"));
    query.bindValue(":location", missingFile.location());
    ASSERT_TRUE(query.exec());

    const auto locationId = [&](const mixxx::FileInfo& fileInfo) {
        QSqlQuery idQuery(dbConnection());
        idQuery.prepare("SELECT id FROM track_locations WHERE location=:location");
        idQuery.bindValue(":location", fileInfo.location());
        EXPECT_TRUE(idQuery.exec() && idQuery.next());
        return DbId(idQuery.value(0));
    };
    const DbId idA = locationId(fileA);
    const DbId idB = locationId(fileB);
    const DbId idMissing = locationId(missingFile);
    ASSERT_TRUE(idA.isValid() && idB.isValid() && idMissing.isValid());
    ASSERT_LT(idA, idB);

    constexpr int kVersion = 1;
    const QByteArray digest = QByteArray::fromHex("00112233445566778899aabbccddeeff");

    EXPECT_FALSE(trackDAO.getAudioDigest(idA));
    EXPECT_EQ(2, trackDAO.countTrackLocationsWithoutAudioDigest(kVersion));
    auto pending = trackDAO.getTrackLocationsWithoutAudioDigest(kVersion, 10);
    ASSERT_EQ(2, pending.size());
    EXPECT_EQ(idA, pending[0].locationId);
    EXPECT_EQ(fileA.location(), pending[0].location);
    EXPECT_EQ(idB, pending[1].locationId);
    EXPECT_EQ(fileB.location(), pending[1].location);
    pending = trackDAO.getTrackLocationsWithoutAudioDigest(kVersion, 1);
    ASSERT_EQ(1, pending.size());
    EXPECT_EQ(idA, pending[0].locationId);

    EXPECT_TRUE(trackDAO.setAudioDigest(idA, digest, kVersion));
    auto stored = trackDAO.getAudioDigest(idA);
    ASSERT_TRUE(stored);
    EXPECT_EQ(digest, stored->digest);
    EXPECT_EQ(kVersion, stored->version);

    EXPECT_TRUE(trackDAO.setAudioDigest(idB, QByteArray(), kVersion));
    stored = trackDAO.getAudioDigest(idB);
    ASSERT_TRUE(stored);
    EXPECT_TRUE(stored->digest.isEmpty());
    EXPECT_EQ(kVersion, stored->version);
    ASSERT_TRUE(query.prepare("SELECT audio_digest IS NULL FROM track_locations WHERE id=:id"));
    query.bindValue(":id", idB.toVariant());
    ASSERT_TRUE(query.exec() && query.next());
    EXPECT_TRUE(query.value(0).toBool());

    EXPECT_TRUE(trackDAO.getTrackLocationsWithoutAudioDigest(kVersion, 10).isEmpty());
    EXPECT_EQ(2, trackDAO.getTrackLocationsWithoutAudioDigest(kVersion + 1, 10).size());
    EXPECT_EQ(0, trackDAO.countTrackLocationsWithoutAudioDigest(kVersion));
    EXPECT_EQ(2, trackDAO.countTrackLocationsWithoutAudioDigest(kVersion + 1));

    EXPECT_EQ(0, trackDAO.getAudioDigestVersionOfExistingTracks());
    EXPECT_FALSE(trackDAO.getLastCompleteAudioDigestScanTime().isValid());
    const QDateTime beforeSet = QDateTime::currentDateTimeUtc().addSecs(-1);
    EXPECT_TRUE(trackDAO.setAudioDigestVersionOfExistingTracks(kVersion));
    EXPECT_EQ(kVersion, trackDAO.getAudioDigestVersionOfExistingTracks());
    const QDateTime completedAt = trackDAO.getLastCompleteAudioDigestScanTime();
    ASSERT_TRUE(completedAt.isValid());
    EXPECT_LE(beforeSet, completedAt);
    EXPECT_LE(completedAt, QDateTime::currentDateTimeUtc());

    EXPECT_FALSE(trackDAO.hasMissingTracksWithAudioDigest(kVersion));
    EXPECT_TRUE(trackDAO.setAudioDigest(idMissing, QByteArray(), kVersion));
    EXPECT_FALSE(trackDAO.hasMissingTracksWithAudioDigest(kVersion));
    EXPECT_TRUE(trackDAO.setAudioDigest(idMissing, digest, kVersion));
    EXPECT_TRUE(trackDAO.hasMissingTracksWithAudioDigest(kVersion));
    EXPECT_FALSE(trackDAO.hasMissingTracksWithAudioDigest(kVersion + 1));

    EXPECT_FALSE(trackDAO.setAudioDigest(DbId(QVariant(9999)), digest, kVersion));
    EXPECT_FALSE(trackDAO.getAudioDigest(DbId(QVariant(9999))));
}

class TrackDAOAudioDigestTest : public TrackDAOTest {
  protected:
    static constexpr const char* kDigestA = "0123456789abcdef0123456789abcdef";

    TrackDAOAudioDigestTest() {
        EXPECT_TRUE(MixxxDb::initDatabaseSchema(
                dbConnection(), MixxxDb::kAudioDigestSchemaVersion));
    }

    TrackDAO& trackDAO() const {
        return internalCollection()->getTrackDAO();
    }

    static QString location(const QString& relativePath) {
        return mixxx::FileInfo(QDir::tempPath() +
                QStringLiteral("/audio_digest_relink/") + relativePath)
                .location();
    }

    TrackId addTrack(const QString& relativePath,
            double duration,
            const char* digestHex = nullptr,
            int digestVersion = mixxx::kAudioDigestVersion) {
        TrackPointer pTrack = Track::newTemporary(
                mixxx::FileAccess(mixxx::FileInfo(location(relativePath))));
        pTrack->setDuration(duration);
        const TrackId trackId = internalCollection()->addTrack(pTrack, false);
        EXPECT_TRUE(trackId.isValid());
        if (digestHex) {
            QSqlQuery query(dbConnection());
            query.prepare(
                    "UPDATE track_locations SET audio_digest=:digest, "
                    "audio_digest_version=:version WHERE location=:location");
            query.bindValue(":digest", QByteArray::fromHex(digestHex));
            query.bindValue(":version", digestVersion);
            query.bindValue(":location", location(relativePath));
            EXPECT_TRUE(query.exec());
            EXPECT_EQ(1, query.numRowsAffected());
        }
        return trackId;
    }

    void markMissing(const QString& relativePath) {
        QSqlQuery query(dbConnection());
        query.prepare("UPDATE track_locations SET fs_deleted=1 WHERE location=:location");
        query.bindValue(":location", location(relativePath));
        EXPECT_TRUE(query.exec());
        EXPECT_EQ(1, query.numRowsAffected());
    }

    QList<RelocatedTrack> detectMovedTracks(const QStringList& addedRelativePaths,
            bool matchByAudioDigest = true,
            const QStringList& unavailableRelativeDirs = {}) {
        QStringList addedTracks;
        for (const auto& relativePath : addedRelativePaths) {
            addedTracks.append(location(relativePath));
        }
        QStringList unavailableRootDirs;
        for (const auto& relativePath : unavailableRelativeDirs) {
            unavailableRootDirs.append(location(relativePath));
        }
        QList<RelocatedTrack> relocatedTracks;
        bool cancel = false;
        EXPECT_TRUE(trackDAO().detectMovedTracks(&relocatedTracks,
                addedTracks,
                &cancel,
                matchByAudioDigest,
                unavailableRootDirs));
        return relocatedTracks;
    }

    bool hasLibraryRow(TrackId trackId) {
        QSqlQuery query(dbConnection());
        query.prepare("SELECT COUNT(*) FROM library WHERE id=:id");
        query.bindValue(":id", trackId.toVariant());
        EXPECT_TRUE(query.exec() && query.next());
        return query.value(0).toInt() == 1;
    }

    bool isMissing(TrackId trackId) {
        QSqlQuery query(dbConnection());
        query.prepare(
                "SELECT fs_deleted FROM track_locations "
                "INNER JOIN library ON library.location=track_locations.id "
                "WHERE library.id=:id");
        query.bindValue(":id", trackId.toVariant());
        EXPECT_TRUE(query.exec() && query.next());
        return query.value(0).toInt() == 1;
    }
};

TEST_F(TrackDAOAudioDigestTest, renamedMovedAndRetaggedFileIsRelocated) {
    const TrackId missingId = addTrack("old/Album/01.mp3", 100, kDigestA);
    markMissing("old/Album/01.mp3");
    const TrackId addedId = addTrack("new/Artist - Title.mp3", 100, kDigestA);

    const auto relocatedTracks = detectMovedTracks({"new/Artist - Title.mp3"});

    ASSERT_EQ(1, relocatedTracks.size());
    EXPECT_EQ(missingId, relocatedTracks.first().updatedTrackRef().getId());
    EXPECT_EQ(addedId, relocatedTracks.first().deletedTrackId());
    EXPECT_EQ(location("new/Artist - Title.mp3"), trackDAO().getTrackLocation(missingId));
    EXPECT_FALSE(isMissing(missingId));
    EXPECT_FALSE(hasLibraryRow(addedId));
}

TEST_F(TrackDAOAudioDigestTest, duplicateOfPresentTrackIsNotRelocated) {
    const TrackId presentId = addTrack("a/x.mp3", 100, kDigestA);
    const TrackId addedId = addTrack("b/y.mp3", 100, kDigestA);

    EXPECT_TRUE(detectMovedTracks({"b/y.mp3"}).isEmpty());
    EXPECT_TRUE(hasLibraryRow(presentId));
    EXPECT_TRUE(hasLibraryRow(addedId));
}

TEST_F(TrackDAOAudioDigestTest, missingTrackWithoutDigestFallsBackToFileName) {
    const TrackId missingId = addTrack("old/t.mp3", 100);
    markMissing("old/t.mp3");
    addTrack("new/t.mp3", 100.3, kDigestA);

    const auto relocatedTracks = detectMovedTracks({"new/t.mp3"});

    ASSERT_EQ(1, relocatedTracks.size());
    EXPECT_EQ(location("new/t.mp3"), trackDAO().getTrackLocation(missingId));
}

TEST_F(TrackDAOAudioDigestTest, longestPathSuffixMatchWins) {
    const TrackId missingIdA = addTrack("old/Album A/01 Intro.mp3", 100, kDigestA);
    const TrackId missingIdB = addTrack("old/Album B/01 Intro.mp3", 100, kDigestA);
    markMissing("old/Album A/01 Intro.mp3");
    markMissing("old/Album B/01 Intro.mp3");
    addTrack("new/Album B/01 Intro.mp3", 100, kDigestA);

    const auto relocatedTracks = detectMovedTracks({"new/Album B/01 Intro.mp3"});

    ASSERT_EQ(1, relocatedTracks.size());
    EXPECT_EQ(missingIdB, relocatedTracks.first().updatedTrackRef().getId());
    EXPECT_TRUE(hasLibraryRow(missingIdA));
    EXPECT_TRUE(isMissing(missingIdA));
}

TEST_F(TrackDAOAudioDigestTest, lowestTrackIdWinsOnEqualPathSuffixMatch) {
    const TrackId missingId1 = addTrack("old1/a.mp3", 100, kDigestA);
    const TrackId missingId2 = addTrack("old2/a.mp3", 100, kDigestA);
    ASSERT_LT(missingId1, missingId2);
    markMissing("old1/a.mp3");
    markMissing("old2/a.mp3");
    addTrack("new/b.mp3", 100, kDigestA);

    const auto relocatedTracks = detectMovedTracks({"new/b.mp3"});

    ASSERT_EQ(1, relocatedTracks.size());
    EXPECT_EQ(missingId1, relocatedTracks.first().updatedTrackRef().getId());
    EXPECT_TRUE(isMissing(missingId2));
}

TEST_F(TrackDAOAudioDigestTest, twoCopiesMovedArePairedByPath) {
    const TrackId missingIdX = addTrack("old/x/t.mp3", 100, kDigestA);
    const TrackId missingIdY = addTrack("old/y/t.mp3", 100, kDigestA);
    markMissing("old/x/t.mp3");
    markMissing("old/y/t.mp3");
    addTrack("new/y/t.mp3", 100, kDigestA);
    addTrack("new/x/t.mp3", 100, kDigestA);

    EXPECT_EQ(2, detectMovedTracks({"new/y/t.mp3", "new/x/t.mp3"}).size());
    EXPECT_EQ(location("new/x/t.mp3"), trackDAO().getTrackLocation(missingIdX));
    EXPECT_EQ(location("new/y/t.mp3"), trackDAO().getTrackLocation(missingIdY));
}

TEST_F(TrackDAOAudioDigestTest, fileUsedByDigestMatchIsNotTakenOverByFileNameMatch) {
    const TrackId missingIdA = addTrack("old/x/t.mp3", 100, kDigestA);
    const TrackId missingIdB = addTrack("old/y/t.mp3", 100);
    markMissing("old/x/t.mp3");
    markMissing("old/y/t.mp3");
    addTrack("new/z/t.mp3", 100, kDigestA);

    const auto relocatedTracks = detectMovedTracks({"new/z/t.mp3"});

    ASSERT_EQ(1, relocatedTracks.size());
    EXPECT_EQ(missingIdA, relocatedTracks.first().updatedTrackRef().getId());
    EXPECT_EQ(location("new/z/t.mp3"), trackDAO().getTrackLocation(missingIdA));
    EXPECT_TRUE(hasLibraryRow(missingIdB));
    EXPECT_TRUE(isMissing(missingIdB));
}

TEST_F(TrackDAOAudioDigestTest, otherDigestVersionIsNotRelocated) {
    addTrack("old/a.mp3", 100, kDigestA, mixxx::kAudioDigestVersion + 1);
    markMissing("old/a.mp3");
    addTrack("new/b.mp3", 100, kDigestA);

    EXPECT_TRUE(detectMovedTracks({"new/b.mp3"}).isEmpty());
}

TEST_F(TrackDAOAudioDigestTest, trackInUnavailableLibraryDirectoryIsNotRelocated) {
    const TrackId missingId = addTrack("usb/a.mp3", 100, kDigestA);
    markMissing("usb/a.mp3");
    addTrack("music/b.mp3", 100, kDigestA);

    EXPECT_TRUE(detectMovedTracks({"music/b.mp3"}, true, {"usb"}).isEmpty());
    EXPECT_TRUE(isMissing(missingId));
}

TEST_F(TrackDAOAudioDigestTest, noDigestMatchingWithoutAudioHashing) {
    addTrack("old/a.mp3", 100, kDigestA);
    markMissing("old/a.mp3");
    addTrack("new/b.mp3", 100, kDigestA);

    EXPECT_TRUE(detectMovedTracks({"new/b.mp3"}, false).isEmpty());
}
// > AI-generated code — end.

// Regression test for the bug where a BPM-locked track without a beatgrid
// loses its lock when reloaded from the database.
// https://github.com/mixxxdj/mixxx/issues/15196
TEST_F(TrackDAOTest, bpmLockPreservedForTrackWithoutBeats) {
    const mixxx::FileInfo fileInfo(
            QDir(QDir::tempPath()), QStringLiteral("bpmlocked-no-beats.mp3"));
    TrackPointer pTrack = Track::newTemporary(mixxx::FileAccess(fileInfo));
    pTrack->setDuration(135);
    // Lock the BPM although the track has no beatgrid at all.
    pTrack->setBpmLocked(true);
    ASSERT_FALSE(pTrack->getBeats());
    ASSERT_TRUE(pTrack->isBpmLocked());

    const TrackId trackId = internalCollection()->addTrack(pTrack, false);
    ASSERT_TRUE(trackId.isValid());

    // Dropping the last reference evicts the track from the cache
    // synchronously (eviction runs as a direct call on this thread), so the
    // lookup below reloads it from the database instead of returning the
    // cached in-memory object whose lock flag was never lost.
    pTrack.reset();
    ASSERT_TRUE(GlobalTrackCacheLocker().isEmpty());

    const TrackPointer pReloaded = internalCollection()->getTrackById(trackId);
    ASSERT_TRUE(pReloaded);
    EXPECT_FALSE(pReloaded->getBeats());
    EXPECT_TRUE(pReloaded->isBpmLocked());
}

TEST_F(TrackDAOTest, markTrackLocationsAsVerifiedRecoversPresentFilesOnly) {
    // Regression cover for both directions of mixxxdj/mixxx#13533:
    //   1. A track erroneously flagged fs_deleted=1 must be revived when the
    //      file is still present in an unchanged-hash directory (the original
    //      bug).
    //   2. A track legitimately flagged fs_deleted=1 because the file was
    //      removed before the saved directory hash was last updated must NOT
    //      be revived on a subsequent unchanged-hash rescan.
    //
    // markTrackLocationsAsVerified is the cleanup-phase entry point that the
    // scanner uses for every verified location, including those collected
    // from unchanged-hash directories. It should clear fs_deleted /
    // needs_verification for exactly the locations passed in, and leave
    // unrelated rows untouched.
    TrackDAO& trackDAO = internalCollection()->getTrackDAO();

    QDir dir(QDir::tempPath() + QStringLiteral("/verified_dir"));
    mixxx::FileInfo presentFile(dir, QStringLiteral("present.mp3"));
    mixxx::FileInfo deletedFile(dir, QStringLiteral("deleted.mp3"));

    TrackPointer pPresent = Track::newTemporary(mixxx::FileAccess(presentFile));
    TrackPointer pDeleted = Track::newTemporary(mixxx::FileAccess(deletedFile));
    pPresent->setDuration(180);
    pDeleted->setDuration(180);

    TrackId presentId = internalCollection()->addTrack(pPresent, false);
    TrackId deletedId = internalCollection()->addTrack(pDeleted, false);
    ASSERT_TRUE(presentId.isValid());
    ASSERT_TRUE(deletedId.isValid());

    // Both rows simulate the post-`invalidateTrackLocationsInLibrary` state at
    // the start of a scan. The "deleted" row additionally carries the
    // fs_deleted=1 that the previous scan's verifyRemainingTracks set when
    // the file disappeared from disk between scans.
    QSqlQuery setQuery(dbConnection());
    setQuery.prepare(
            "UPDATE track_locations "
            "SET fs_deleted=:fs_deleted, needs_verification=1 "
            "WHERE location=:location");
    setQuery.bindValue(":fs_deleted", 1);
    setQuery.bindValue(":location", presentFile.location());
    ASSERT_TRUE(setQuery.exec());
    setQuery.bindValue(":fs_deleted", 1);
    setQuery.bindValue(":location", deletedFile.location());
    ASSERT_TRUE(setQuery.exec());

    // The recursive scanner only feeds locations whose file is currently
    // present in the directory into markTrackLocationsAsVerified. Simulate
    // that for a delete-then-rescan: only `presentFile` is in the list.
    trackDAO.markTrackLocationsAsVerified(QStringList{presentFile.location()});

    QSqlQuery readQuery(dbConnection());
    readQuery.prepare(
            "SELECT fs_deleted, needs_verification FROM track_locations "
            "WHERE location=:location");

    readQuery.bindValue(":location", presentFile.location());
    ASSERT_TRUE(readQuery.exec());
    ASSERT_TRUE(readQuery.next());
    EXPECT_EQ(0, readQuery.value(0).toInt())
            << "fs_deleted should be cleared for a still-present file";
    EXPECT_EQ(0, readQuery.value(1).toInt())
            << "needs_verification should be cleared for a still-present file";

    readQuery.bindValue(":location", deletedFile.location());
    ASSERT_TRUE(readQuery.exec());
    ASSERT_TRUE(readQuery.next());
    EXPECT_EQ(1, readQuery.value(0).toInt())
            << "fs_deleted must be preserved for a file no longer in the directory";
    EXPECT_EQ(1, readQuery.value(1).toInt())
            << "needs_verification must remain set so verifyRemainingTracks can confirm deletion";
}

TEST_F(TrackDAOTest, deletingHistoryPlaylistsUpdatesPlayCounter) {
    const TrackPointer pTrack = getOrAddTrackByLocation(
            getTestDir().filePath(QStringLiteral("id3-test-data/cover-test-png.mp3")));
    ASSERT_TRUE(pTrack);
    const TrackId trackId = pTrack->getId();
    ASSERT_TRUE(trackId.isValid());

    PlaylistDAO& playlistDao = internalCollection()->getPlaylistDAO();
    const int historyId = playlistDao.createPlaylist(
            QStringLiteral("history"), PlaylistDAO::PLHT_SET_LOG);
    ASSERT_NE(kInvalidPlaylistId, historyId);
    ASSERT_TRUE(playlistDao.appendTrackToPlaylist(trackId, historyId));

    QSqlQuery query(dbConnection());
    ASSERT_TRUE(query.prepare("UPDATE library SET timesplayed=1 WHERE id=:id"));
    query.bindValue(":id", trackId.toVariant());
    ASSERT_TRUE(query.exec());

    ASSERT_TRUE(playlistDao.deletePlaylists(QStringList{QString::number(historyId)}));

    ASSERT_TRUE(query.prepare("SELECT timesplayed FROM library WHERE id=:id"));
    query.bindValue(":id", trackId.toVariant());
    ASSERT_TRUE(query.exec());
    ASSERT_TRUE(query.next());
    EXPECT_EQ(0, query.value(0).toInt());
}

TEST_F(TrackDAOTest, swappedHotcuesAreSaved) {
    TrackPointer pTrack = getOrAddTrackByLocation(
            getTestDir().filePath(QStringLiteral("id3-test-data/artist.mp3")));
    ASSERT_TRUE(pTrack);
    const TrackId trackId = pTrack->getId();
    pTrack->createAndAddCue(mixxx::CueType::HotCue,
            0,
            mixxx::audio::FramePos(1000),
            mixxx::audio::kInvalidFramePos);
    pTrack->createAndAddCue(mixxx::CueType::HotCue,
            1,
            mixxx::audio::FramePos(5000),
            mixxx::audio::kInvalidFramePos);
    pTrack.reset();
    ASSERT_TRUE(GlobalTrackCacheLocker().isEmpty());

    // cues loaded from the db are clean the swap has to mark them dirty
    pTrack = trackCollectionManager()->getTrackById(trackId);
    ASSERT_TRUE(pTrack);
    pTrack->swapHotcues(0, 1);
    pTrack.reset();
    ASSERT_TRUE(GlobalTrackCacheLocker().isEmpty());

    pTrack = trackCollectionManager()->getTrackById(trackId);
    ASSERT_TRUE(pTrack);
    ASSERT_TRUE(pTrack->findHotcueByIndex(0));
    ASSERT_TRUE(pTrack->findHotcueByIndex(1));
    EXPECT_EQ(mixxx::audio::FramePos(5000), pTrack->findHotcueByIndex(0)->getPosition());
    EXPECT_EQ(mixxx::audio::FramePos(1000), pTrack->findHotcueByIndex(1)->getPosition());
}
