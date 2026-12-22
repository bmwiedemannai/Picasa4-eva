#pragma once

#include <QHash>
#include <QString>
#include <QVariantList>

struct EmailDraftResult {
    bool success = false;
    QString emlPath;
    int itemCount = 0;
    bool wasResized = false;
    qint64 totalAttachmentBytes = 0;
    QString errorMessage;
};

class MediaImageProvider;

class EmailDraftBuilder {
public:
    static EmailDraftResult buildDraftEml(const QVariantList& selectionTray,
                                          qint64 maxTotalBytes = 19LL * 1024 * 1024,
                                          const QHash<qint64, QString>& collectionDescriptions = {},
                                          MediaImageProvider* mediaProvider = nullptr,
                                          const QString& draftDir = {});

    static QString defaultDraftDir();
    static int removeStaleDrafts(const QString& dir, qint64 maxAgeSecs = 24 * 3600);
    // Also sweeps the system temp dir where older versions left drafts.
    static void cleanupStaleDrafts();
};
