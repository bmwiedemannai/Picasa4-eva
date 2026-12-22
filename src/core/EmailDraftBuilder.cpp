#include "EmailDraftBuilder.h"
#include "cache/MediaImageProvider.h"
#include "cache/WinImageDecoder.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTransform>
#include <QUuid>

#include <algorithm>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace {

const QString kDraftFilePrefix = QStringLiteral("Picasa4-eva_Email_");

bool ensurePrivateDir(const QString& dirPath) {
    if (dirPath.isEmpty()) return false;
    QDir().mkpath(dirPath);
    // Check before chmod so a planted symlink/junction target is never touched.
    const QFileInfo fi(dirPath);
    if (fi.isSymLink() || fi.isJunction() || !fi.isDir()) return false;
#ifdef Q_OS_UNIX
    if (fi.ownerId() != static_cast<uint>(::geteuid())) return false;
    QFile::setPermissions(dirPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    if (QFileInfo(dirPath).permissions() & (QFileDevice::WriteGroup | QFileDevice::WriteOther)) return false;
#endif
    return true;
}

// Strips control chars to block header injection; encodes non-ASCII / long / "=?" via RFC 2047.
QByteArray formatSubjectHeader(const QString& text) {
    QString val = text;
    for (QChar& c : val) {
        if (c.category() == QChar::Other_Control || c == QChar::LineSeparator || c == QChar::ParagraphSeparator)
            c = QLatin1Char(' ');
    }
    val = val.simplified();
    const bool plainAscii = !val.contains(QLatin1String("=?")) && std::all_of(
        val.cbegin(), val.cend(), [](QChar c) { return c.unicode() >= 0x20 && c.unicode() <= 0x7e; });
    if (plainAscii && 9 + val.size() <= 78) return "Subject: " + val.toLatin1() + "\r\n";

    // 39 raw UTF-8 bytes -> 52 base64 + 12 framing = 64 chars (<= 75/word, <= 76/line with "Subject: ").
    QByteArrayList words;
    QByteArray cur;
    for (qsizetype i = 0; i < val.size();) {
        const qsizetype u = (val.at(i).isHighSurrogate() && i + 1 < val.size() && val.at(i + 1).isLowSurrogate()) ? 2 : 1;
        const QByteArray bytes = QStringView(val).mid(i, u).toUtf8();
        i += u;
        if (!cur.isEmpty() && cur.size() + bytes.size() > 39) {
            words.push_back("=?UTF-8?B?" + cur.toBase64() + "?=");
            cur.clear();
        }
        cur += bytes;
    }
    words.push_back("=?UTF-8?B?" + cur.toBase64() + "?=");
    return "Subject: " + words.join("\r\n ") + "\r\n";
}

// Sanitizes attachment names to safe, unique ASCII ([A-Za-z0-9._-]) for universal MIME compatibility.
QString sanitizeAsciiAttachmentName(const QString& filename, QSet<QString>& usedLower) {
    static const QRegularExpression extRe(QStringLiteral("^[A-Za-z0-9]{1,10}$"));
    static const QRegularExpression nonSafeRe(QStringLiteral("[^A-Za-z0-9.-]+"));
    static const QRegularExpression trimRe(QStringLiteral("^[._-]+|[._-]+$"));

    const QString leaf = filename.mid(qMax(filename.lastIndexOf('/'), filename.lastIndexOf('\\')) + 1);
    const qsizetype dot = leaf.lastIndexOf('.');
    const bool hasExt = dot > 0 && extRe.match(leaf.mid(dot + 1)).hasMatch();
    const QString ext = hasExt ? leaf.mid(dot) : QString();

    QString base = hasExt ? leaf.left(dot) : leaf;
    base.replace(nonSafeRe, QStringLiteral("_")).truncate(64);
    base.remove(trimRe);
    if (base.isEmpty()) base = QStringLiteral("attachment");

    QString name = base + ext;
    for (int n = 2; usedLower.contains(name.toLower()); ++n) {
        name = QStringLiteral("%1_%2%3").arg(base).arg(n).arg(ext);
    }
    usedLower.insert(name.toLower());
    return name;
}

QByteArray toBase64Lines(const QByteArray& raw) {
    QByteArray b64 = raw.toBase64();
    QByteArray out;
    out.reserve(b64.size() + (b64.size() / 76) * 2 + 4);
    for (int i = 0; i < b64.size(); i += 76) {
        out.append(b64.mid(i, 76));
        out.append("\r\n");
    }
    return out;
}

QImage decodeFullImage(const QString& fullPath, int userRotation) {
    QImageReader reader(fullPath);
    reader.setAutoTransform(true);
    QImage img = reader.read();
    if (img.isNull()) {
        img = WinImageDecoder::loadWicImage(fullPath);
    }
    if (img.isNull()) {
        img = WinImageDecoder::loadShellThumbnail(fullPath, 1024);
    }
    int rot = ((userRotation % 360) + 360) % 360;
    if (!img.isNull() && rot != 0) {
        img = img.transformed(QTransform().rotate(rot), Qt::SmoothTransformation);
    }
    return img;
}

QByteArray encodeJpeg(const QImage& img, int maxEdge, int quality) {
    QImage scaled = img;
    if (maxEdge > 0 && (scaled.width() > maxEdge || scaled.height() > maxEdge)) {
        scaled = scaled.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    scaled.save(&buf, "JPEG", quality);
    return bytes;
}

struct PreparedAttachment {
    QString filename;
    QString mimeType;
    QByteArray data;
    QByteArray thumbJpeg;
    bool isImage = true;
};

QString htmlEscape(const QString& s) {
    QString out = s;
    out.replace('&', "&amp;");
    out.replace('<', "&lt;");
    out.replace('>', "&gt;");
    out.replace('"', "&quot;");
    return out;
}

} // namespace

EmailDraftResult EmailDraftBuilder::buildDraftEml(const QVariantList& selectionTray,
                                                  qint64 maxTotalBytes,
                                                  const QHash<qint64, QString>& collectionDescriptions,
                                                  MediaImageProvider* mediaProvider,
                                                  const QString& draftDir) {
    EmailDraftResult res;
    if (selectionTray.isEmpty()) {
        res.errorMessage = "Selection tray is empty.";
        return res;
    }

    // Determine album / collection title and optional description from selected items
    QSet<QString> collectionNames;
    QStringList descriptions;
    QSet<QString> seenDescriptions;
    qint64 totalOriginalBytes = 0;
    for (const auto& v : selectionTray) {
        QVariantMap m = v.toMap();
        QString col = m.value("collectionName").toString().trimmed();
        if (col.isEmpty()) {
            col = QFileInfo(m.value("fullPath").toString()).dir().dirName();
        }
        if (!col.isEmpty()) collectionNames.insert(col);

        const qint64 colId = m.value("collectionId").toLongLong();
        QString desc = (colId > 0 && collectionDescriptions.contains(colId))
            ? collectionDescriptions.value(colId).trimmed()
            : m.value("collectionDescription").toString().trimmed();
        if (!desc.isEmpty() && !seenDescriptions.contains(desc)) {
            seenDescriptions.insert(desc);
            descriptions.push_back(desc);
        }

        totalOriginalBytes += QFileInfo(m.value("fullPath").toString()).size();
    }

    QString albumLabel;
    if (collectionNames.size() == 1) {
        albumLabel = *collectionNames.constBegin();
    } else if (collectionNames.size() > 1) {
        QStringList list = collectionNames.values();
        list.sort();
        albumLabel = list.size() <= 2 ? list.join(" & ") : (list.first() + " and other albums");
    } else {
        albumLabel = "Picasa 4 (ever)";
    }

    const QString albumDescription = descriptions.join(" • ");

    QMimeDatabase mimeDb;
    QVector<PreparedAttachment> items;
    QVector<QImage> decodedImages;
    items.reserve(selectionTray.size());
    decodedImages.resize(selectionTray.size());

    const bool needsResize = (totalOriginalBytes > maxTotalBytes);

    for (int i = 0; i < selectionTray.size(); ++i) {
        QVariantMap m = selectionTray[i].toMap();
        QString fullPath = m.value("fullPath").toString();
        QString filename = m.value("filename").toString();
        int mediaType = m.value("mediaType", 0).toInt();
        int rot = m.value("rotation", 0).toInt();
        QString editStackJson = m.value("editStackJson").toString();
        QFileInfo fi(fullPath);

        PreparedAttachment att;
        att.filename = filename.isEmpty() ? fi.fileName() : filename;
        att.isImage = (mediaType == 0);
        QMimeType mt = mimeDb.mimeTypeForFile(fi, QMimeDatabase::MatchExtension);
        att.mimeType = mt.isValid() ? mt.name() : "application/octet-stream";

        const MediaEditParams editParams = MediaEditParams::fromJson(editStackJson, rot);

        // Generate rendered image (with non-destructive edits & rotation) for inline thumbnail and attachment
        QImage thumbImg;
        if (att.isImage) {
            if (mediaProvider) {
                thumbImg = mediaProvider->renderImage(fullPath, editParams);
            }
            if (thumbImg.isNull()) {
                thumbImg = decodeFullImage(fullPath, rot);
            }
        } else {
            thumbImg = WinImageDecoder::loadShellThumbnail(fullPath, 280);
        }

        if (!thumbImg.isNull()) {
            att.thumbJpeg = encodeJpeg(thumbImg, 280, 80);
            if (att.isImage && needsResize) {
                decodedImages[i] = thumbImg; // Keep full-res rendered image for resizing pass
            }
        }

        if (!needsResize || !att.isImage) {
            if (att.isImage && editParams.hasEdits() && !thumbImg.isNull()) {
                // Bake non-destructive edits/rotation into high-quality JPEG attachment
                att.data = encodeJpeg(thumbImg, 0, 92);
                att.mimeType = "image/jpeg";
                att.filename = QFileInfo(att.filename).completeBaseName() + ".jpg";
            } else {
                QFile f(fullPath);
                if (f.open(QIODevice::ReadOnly)) {
                    att.data = f.readAll();
                }
            }
        }
        items.push_back(att);
    }

    // Smart iterative resizing across all images if total exceeds 20 MB threshold
    if (needsResize) {
        res.wasResized = true;
        struct ResizeStep { int maxEdge; int quality; };
        const ResizeStep steps[] = {
            {2048, 85}, {1600, 82}, {1280, 78}, {1024, 75}, {800, 70}, {640, 65}
        };

        for (const auto& step : steps) {
            qint64 runningTotal = 0;
            for (int i = 0; i < items.size(); ++i) {
                if (items[i].isImage && !decodedImages[i].isNull()) {
                    items[i].data = encodeJpeg(decodedImages[i], step.maxEdge, step.quality);
                    items[i].mimeType = "image/jpeg";
                    QFileInfo fi(items[i].filename);
                    items[i].filename = fi.completeBaseName() + ".jpg";
                }
                runningTotal += items[i].data.size();
            }
            if (runningTotal <= maxTotalBytes) {
                break;
            }
        }
    }

    // Compute final total attachment size
    qint64 finalBytes = 0;
    for (const auto& att : items) finalBytes += att.data.size();
    res.totalAttachmentBytes = finalBytes;
    res.itemCount = items.size();

    // Build HTML email body with embedded CID thumbnails
    QString html;
    html += "<!DOCTYPE html><html><head><meta charset=\"utf-8\"></head>"
            "<body style=\"margin:0;padding:20px;background-color:#f1f5f9;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,Arial,sans-serif;color:#1e293b;\">"
            "<div style=\"max-width:680px;margin:0 auto;\">"
            "<p style=\"margin:0 0 12px 0;font-size:14px;line-height:1.5;color:#1e293b;\">Hello.</p>"
            "<p style=\"margin:0 0 16px 0;font-size:14px;line-height:1.5;\">&nbsp;</p>"
            "<div style=\"background:#ffffff;border-radius:10px;border:1px solid #e2e8f0;overflow:hidden;\">"
            "<div style=\"background:linear-gradient(135deg,#2563eb,#1d4ed8);padding:20px 24px;color:#ffffff;\">"
            "<h2 style=\"margin:0;font-size:20px;font-weight:600;\">Photos from " + htmlEscape(albumLabel) + "</h2>";
    if (!albumDescription.isEmpty()) {
        html += "<p style=\"margin:6px 0 0 0;font-size:13px;line-height:1.45;color:#e0e7ff;\">" + htmlEscape(albumDescription) + "</p>";
    }
    html += "</div>"
            "<div style=\"padding:20px 24px;\">"
            "<p style=\"margin:0 0 16px 0;font-size:14px;line-height:1.5;color:#334155;\">"
            "Attached are photos from <strong>" + htmlEscape(albumLabel) + "</strong>. Please find below thumbnail images."
            "</p>"
            "<table role=\"presentation\" cellpadding=\"6\" cellspacing=\"0\" width=\"100%\" style=\"border-collapse:collapse;\">";

    const int cols = 3;
    for (int i = 0; i < items.size(); ++i) {
        if (i % cols == 0) html += "<tr>";
        html += "<td width=\"33%\" align=\"center\" valign=\"top\" style=\"padding:6px;\">";
        html += "<div style=\"background:#f8fafc;border:1px solid #e2e8f0;border-radius:6px;padding:6px;\">";
        if (!items[i].thumbJpeg.isEmpty()) {
            html += QString("<img src=\"cid:thumb_%1@picasa4eva\" alt=\"%2\" style=\"display:block;max-width:180px;max-height:150px;width:auto;height:auto;border-radius:4px;margin:0 auto 6px auto;\"/>")
                        .arg(i)
                        .arg(htmlEscape(items[i].filename));
        }
        html += QString("<div style=\"font-size:11px;color:#475569;word-break:break-word;\">%1</div>")
                    .arg(htmlEscape(items[i].filename));
        html += "</div></td>";
        if (i % cols == cols - 1 || i == items.size() - 1) {
            int rem = (i % cols == cols - 1) ? 0 : (cols - 1 - (i % cols));
            for (int r = 0; r < rem; ++r) html += "<td width=\"33%\"></td>";
            html += "</tr>";
        }
    }

    html += "</table>";
    if (res.wasResized) {
        double mb = finalBytes / (1024.0 * 1024.0);
        html += QString("<p style=\"margin:16px 0 0 0;font-size:11px;color:#64748b;\">"
                        "Note: Attached images were automatically resized to stay under the 20 MB email limit (total: %1 MB).</p>")
                    .arg(mb, 0, 'f', 1);
    }
    html += "</div>"
            "<div style=\"background:#f8fafc;border-top:1px solid #e2e8f0;padding:12px 24px;font-size:11px;color:#94a3b8;\">"
            "Sent with Picasa 4 (ever)"
            "</div></div></div></body></html>";

    // Assemble RFC 5322 .eml with X-Unsent: 1 so email clients open it directly in Compose mode
    QString mixedBoundary = "LUMINA_MIXED_" + QUuid::createUuid().toString(QUuid::Id128);
    QString relatedBoundary = "LUMINA_REL_" + QUuid::createUuid().toString(QUuid::Id128);

    QByteArray eml;
    eml.append("X-Unsent: 1\r\n");
    eml.append("MIME-Version: 1.0\r\n");
    eml.append(formatSubjectHeader("Photos from " + albumLabel));
    eml.append(("Content-Type: multipart/mixed; boundary=\"" + mixedBoundary + "\"\r\n\r\n").toUtf8());

    // Part 1: multipart/related (HTML + inline CID thumbnails)
    eml.append(("--" + mixedBoundary + "\r\n").toUtf8());
    eml.append(("Content-Type: multipart/related; boundary=\"" + relatedBoundary + "\"\r\n\r\n").toUtf8());

    eml.append(("--" + relatedBoundary + "\r\n").toUtf8());
    eml.append("Content-Type: text/html; charset=\"utf-8\"\r\n");
    eml.append("Content-Transfer-Encoding: base64\r\n\r\n");
    eml.append(toBase64Lines(html.toUtf8()));
    eml.append("\r\n");

    for (int i = 0; i < items.size(); ++i) {
        if (items[i].thumbJpeg.isEmpty()) continue;
        eml.append(("--" + relatedBoundary + "\r\n").toUtf8());
        eml.append("Content-Type: image/jpeg; name=\"thumb_" + QByteArray::number(i) + ".jpg\"\r\n");
        eml.append("Content-Transfer-Encoding: base64\r\n");
        eml.append("Content-ID: <thumb_" + QByteArray::number(i) + "@picasa4eva>\r\n");
        eml.append("Content-Disposition: inline; filename=\"thumb_" + QByteArray::number(i) + ".jpg\"\r\n\r\n");
        eml.append(toBase64Lines(items[i].thumbJpeg));
        eml.append("\r\n");
    }
    eml.append(("--" + relatedBoundary + "--\r\n\r\n").toUtf8());

    // Part 2..N: Full (or smart-resized) file attachments
    QSet<QString> usedAttachmentNames;
    for (const auto& att : items) {
        if (att.data.isEmpty()) continue;
        const QByteArray safeName = sanitizeAsciiAttachmentName(att.filename, usedAttachmentNames).toLatin1();
        eml.append(("--" + mixedBoundary + "\r\n").toUtf8());
        eml.append("Content-Type: " + att.mimeType.toLatin1() + "; name=\"" + safeName + "\"\r\n");
        eml.append("Content-Transfer-Encoding: base64\r\n");
        eml.append("Content-Disposition: attachment; filename=\"" + safeName + "\"\r\n\r\n");
        eml.append(toBase64Lines(att.data));
        eml.append("\r\n");
    }
    eml.append(("--" + mixedBoundary + "--\r\n").toUtf8());

    // The mail client opens the draft after we return, so only stale ones are removed.
    const QString dir = draftDir.isEmpty() ? defaultDraftDir() : draftDir;
    if (!ensurePrivateDir(dir)) {
        res.errorMessage = "Could not create a private folder for the email draft.";
        return res;
    }
    if (draftDir.isEmpty()) {
        cleanupStaleDrafts();
    } else {
        removeStaleDrafts(dir);
    }

    const QString emlPath = QDir(dir).filePath(
        kDraftFilePrefix + QUuid::createUuid().toString(QUuid::Id128) + QLatin1String(".eml"));

    QSaveFile outFile(emlPath);
    if (!outFile.open(QIODevice::WriteOnly)) {
        res.errorMessage = "Could not write email draft file.";
        return res;
    }
    outFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (outFile.write(eml) != eml.size() || !outFile.commit()) {
        res.errorMessage = "Could not write email draft file: " + outFile.errorString();
        return res;
    }

    res.success = true;
    res.emlPath = emlPath;
    return res;
}

QString EmailDraftBuilder::defaultDraftDir() {
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QLatin1String("/EmailDrafts");
}

int EmailDraftBuilder::removeStaleDrafts(const QString& dir, qint64 maxAgeSecs) {
    if (dir.isEmpty()) return 0;
    const QDateTime cutoff = QDateTime::currentDateTimeUtc().addSecs(-maxAgeSecs);
    const auto entries = QDir(dir).entryInfoList({kDraftFilePrefix + QLatin1Char('*')},
                                                 QDir::Files | QDir::NoSymLinks);
    int removed = 0;
    for (const QFileInfo& entry : entries) {
        if (entry.isSymLink() || entry.isJunction() || !entry.isFile()) continue;
#ifdef Q_OS_UNIX
        if (entry.ownerId() != static_cast<uint>(::geteuid())) continue;
#endif
        if (entry.lastModified().toUTC() >= cutoff) continue;
        if (QFile::remove(entry.absoluteFilePath())) ++removed;
    }
    return removed;
}

void EmailDraftBuilder::cleanupStaleDrafts() {
    removeStaleDrafts(defaultDraftDir());
    removeStaleDrafts(QStandardPaths::writableLocation(QStandardPaths::TempLocation));
}
