#include "database/schemamanager.h"

#include <QSqlQuery>

#include "library/dao/settingsdao.h"
#include "test/mixxxdbtest.h"

class SchemaManagerTest : public MixxxDbTest {};

TEST_F(SchemaManagerTest, UpgradeFromPreviousToNextVersion) {
    // Verify that all schema migrations work as expected
    for (int currentVersion = 0;
            currentVersion < MixxxDb::kAudioDigestSchemaVersion;
            ++currentVersion) {
        const auto targetVersion = currentVersion + 1;
        SchemaManager schemaManager(dbConnection());

        {
            const auto result = schemaManager.upgradeToSchemaVersion(
                    targetVersion, MixxxDb::kDefaultSchemaFile);
            EXPECT_EQ(SchemaManager::Result::UpgradeSucceeded, result);
            EXPECT_EQ(targetVersion, schemaManager.readCurrentVersion());
            EXPECT_EQ(targetVersion, schemaManager.readLastUsedVersion());
        }

        {
            const auto result = schemaManager.upgradeToSchemaVersion(
                    targetVersion, MixxxDb::kDefaultSchemaFile);
            EXPECT_EQ(SchemaManager::Result::CurrentVersion, result);
            EXPECT_EQ(targetVersion, schemaManager.readCurrentVersion());
            EXPECT_EQ(targetVersion, schemaManager.readLastUsedVersion());
        }

        const auto minCompatibleVersion = schemaManager.readMinBackwardsCompatibleVersion();
        ASSERT_TRUE(minCompatibleVersion <= targetVersion);
        if (minCompatibleVersion == targetVersion) {
            continue;
        }

        // Verify that backwards compatibility works as advertised

        {
            const auto result = schemaManager.upgradeToSchemaVersion(
                    minCompatibleVersion, MixxxDb::kDefaultSchemaFile);
            EXPECT_EQ(SchemaManager::Result::NewerVersionBackwardsCompatible, result);
            EXPECT_EQ(targetVersion, schemaManager.readCurrentVersion());
            EXPECT_EQ(minCompatibleVersion, schemaManager.readLastUsedVersion());
        }

        if (minCompatibleVersion > 0) {
            const auto result = schemaManager.upgradeToSchemaVersion(
                    minCompatibleVersion - 1, MixxxDb::kDefaultSchemaFile);
            EXPECT_EQ(SchemaManager::Result::NewerVersionIncompatible, result);
            EXPECT_EQ(targetVersion, schemaManager.readCurrentVersion());
            EXPECT_EQ(minCompatibleVersion, schemaManager.readLastUsedVersion());
        }

        {
            const auto result = schemaManager.upgradeToSchemaVersion(
                    targetVersion, MixxxDb::kDefaultSchemaFile);
            EXPECT_EQ(SchemaManager::Result::UpgradeSucceeded, result);
            EXPECT_EQ(targetVersion, schemaManager.readCurrentVersion());
            EXPECT_EQ(targetVersion, schemaManager.readLastUsedVersion());
        }
    }
}

TEST_F(SchemaManagerTest, NonExistentSchema) {
    SchemaManager schemaManager(dbConnection());
    SchemaManager::Result result = schemaManager.upgradeToSchemaVersion(
            MixxxDb::kRequiredSchemaVersion, ":file_doesnt_exist.xml");
    EXPECT_EQ(SchemaManager::Result::SchemaError, result);
}

TEST_F(SchemaManagerTest, UpgradeFailed) {
    // Establish preconditions for test
    {
        // Upgrade to version 3 to get the modern library table.
        SchemaManager schemaManager(dbConnection());
        SchemaManager::Result result = schemaManager.upgradeToSchemaVersion(
                3, MixxxDb::kDefaultSchemaFile);
        ASSERT_EQ(SchemaManager::Result::UpgradeSucceeded, result);

        // Drop a table that is expected to exist.
        QSqlQuery query(dbConnection());
        ASSERT_TRUE(query.exec("DROP TABLE PlaylistTracks"));
    }

    SchemaManager schemaManager(dbConnection());
    SchemaManager::Result result = schemaManager.upgradeToSchemaVersion(
            MixxxDb::kRequiredSchemaVersion, MixxxDb::kDefaultSchemaFile);
    EXPECT_EQ(SchemaManager::Result::UpgradeFailed, result);
}

// > AI-generated code — start. Written by an AI agent (Claude); review before reuse.

namespace {

bool hasColumn(const QSqlDatabase& database, const QString& table, const QString& column) {
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
        return false;
    }
    while (query.next()) {
        if (query.value(QStringLiteral("name")).toString() == column) {
            return true;
        }
    }
    return false;
}

bool hasAudioDigestColumns(const QSqlDatabase& database) {
    const bool hasDigest = hasColumn(
            database, QStringLiteral("track_locations"), QStringLiteral("audio_digest"));
    const bool hasVersion = hasColumn(database,
            QStringLiteral("track_locations"),
            QStringLiteral("audio_digest_version"));
    EXPECT_EQ(hasDigest, hasVersion);
    return hasDigest && hasVersion;
}

bool hasAudioDigestIndex(const QSqlDatabase& database) {
    QSqlQuery query(database);
    return query.exec(QStringLiteral(
                   "SELECT 1 FROM sqlite_master WHERE type='index' "
                   "AND name='idx_track_locations_audio_digest'")) &&
            query.next();
}

} // namespace

TEST_F(SchemaManagerTest, AudioDigestColumnsOnlyWithAudioHashing) {
    SchemaManager schemaManager(dbConnection());

    const int versionWithoutHashing = MixxxDb::requiredSchemaVersion(false);
    EXPECT_EQ(MixxxDb::kRequiredSchemaVersion, versionWithoutHashing);
    ASSERT_EQ(SchemaManager::Result::UpgradeSucceeded,
            schemaManager.upgradeToSchemaVersion(
                    versionWithoutHashing, MixxxDb::kDefaultSchemaFile));
    EXPECT_EQ(versionWithoutHashing, schemaManager.readCurrentVersion());
    EXPECT_FALSE(hasAudioDigestColumns(dbConnection()));
    EXPECT_FALSE(hasAudioDigestIndex(dbConnection()));

    const int versionWithHashing = MixxxDb::requiredSchemaVersion(true);
    EXPECT_EQ(MixxxDb::kAudioDigestSchemaVersion, versionWithHashing);
    EXPECT_LT(versionWithoutHashing, versionWithHashing);
    ASSERT_EQ(SchemaManager::Result::UpgradeSucceeded,
            schemaManager.upgradeToSchemaVersion(
                    versionWithHashing, MixxxDb::kDefaultSchemaFile));
    EXPECT_EQ(versionWithHashing, schemaManager.readCurrentVersion());
    EXPECT_TRUE(hasAudioDigestColumns(dbConnection()));
    EXPECT_TRUE(hasAudioDigestIndex(dbConnection()));

    EXPECT_EQ(SchemaManager::Result::NewerVersionBackwardsCompatible,
            schemaManager.upgradeToSchemaVersion(
                    versionWithoutHashing, MixxxDb::kDefaultSchemaFile));
    EXPECT_EQ(versionWithHashing, schemaManager.readCurrentVersion());
    EXPECT_EQ(versionWithoutHashing, schemaManager.readLastUsedVersion());
    EXPECT_TRUE(hasAudioDigestColumns(dbConnection()));
}

TEST_F(SchemaManagerTest, ReapplyAudioDigestMigration) {
    {
        SchemaManager schemaManager(dbConnection());
        ASSERT_EQ(SchemaManager::Result::UpgradeSucceeded,
                schemaManager.upgradeToSchemaVersion(
                        MixxxDb::kAudioDigestSchemaVersion, MixxxDb::kDefaultSchemaFile));
        ASSERT_TRUE(hasAudioDigestColumns(dbConnection()));
    }

    // As after switching between development branches
    const SettingsDAO settingsDao(dbConnection());
    ASSERT_TRUE(settingsDao.setValue(QStringLiteral("mixxx.schema.version"),
            MixxxDb::kAudioDigestSchemaVersion - 1));
    ASSERT_TRUE(settingsDao.setValue(QStringLiteral("mixxx.schema.last_used_version"),
            MixxxDb::kAudioDigestSchemaVersion - 1));

    // Adding the existing columns again fails with "duplicate column",
    // which is ignored
    SchemaManager schemaManager(dbConnection());
    ASSERT_EQ(MixxxDb::kAudioDigestSchemaVersion - 1, schemaManager.readCurrentVersion());
    EXPECT_EQ(SchemaManager::Result::UpgradeSucceeded,
            schemaManager.upgradeToSchemaVersion(
                    MixxxDb::kAudioDigestSchemaVersion, MixxxDb::kDefaultSchemaFile));
    EXPECT_EQ(MixxxDb::kAudioDigestSchemaVersion, schemaManager.readCurrentVersion());
    EXPECT_TRUE(hasAudioDigestColumns(dbConnection()));
    EXPECT_TRUE(hasAudioDigestIndex(dbConnection()));
}

// > AI-generated code — end.
