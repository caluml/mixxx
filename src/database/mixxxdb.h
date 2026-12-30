#pragma once

#include "preferences/usersettings.h"
#include "util/db/dbconnectionpool.h"

class QSqlDatabase;

class MixxxDb : public QObject {
    Q_OBJECT

  public:
    static const QString kDefaultSchemaFile;

    static const int kRequiredSchemaVersion;

    // > AI-generated code — start. Written by an AI agent (Claude); review before reuse.
    static const int kAudioDigestSchemaVersion;

    static int requiredSchemaVersion(bool enableAudioHashing) {
        return enableAudioHashing ? kAudioDigestSchemaVersion : kRequiredSchemaVersion;
    }
    // > AI-generated code — end.

    static bool initDatabaseSchema(
            const QSqlDatabase& database,
            int schemaVersion = kRequiredSchemaVersion,
            const QString& schemaFile = kDefaultSchemaFile);

    explicit MixxxDb(
            const UserSettingsPointer& pConfig,
            bool inMemoryConnection = false);

    mixxx::DbConnectionPoolPtr connectionPool() const {
        return m_pDbConnectionPool;
    }

  private:
    mixxx::DbConnectionPoolPtr m_pDbConnectionPool;
};
