/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "UpdateDownloader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>

#include <utility>

namespace synergy::gui::update {
namespace {

constexpr qint64 kMaxPackageSize = 512LL * 1024 * 1024;
constexpr qint64 kParallelThreshold = 8LL * 1024 * 1024;
constexpr int kRangeCount = 3;

const auto kSha256Pattern = QRegularExpression(QStringLiteral("^[0-9a-f]{64}$"));

int defaultPort(const QUrl &url)
{
  return url.scheme() == QLatin1String("https") ? 443 : 80;
}

bool sameOrigin(const QUrl &url, const QUrl &origin)
{
  return url.scheme() == origin.scheme() && url.host() == origin.host() &&
         url.port(defaultPort(url)) == origin.port(defaultPort(origin));
}

bool isRetryableInterruption(QNetworkReply::NetworkError error)
{
  using enum QNetworkReply::NetworkError;
  if (error == RemoteHostClosedError || error == TimeoutError)
    return true;
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0) && QT_VERSION < QT_VERSION_CHECK(6, 10, 1)
  return error == OperationCanceledError;
#else
  return false;
#endif
}

bool mayTryAlternateSource(const QNetworkReply &reply)
{
  using enum QNetworkReply::NetworkError;
  if (reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() >= 400)
    return false;
  const auto error = reply.error();
  return error == ConnectionRefusedError || error == HostNotFoundError || error == TemporaryNetworkFailureError ||
         error == NetworkSessionFailedError || isRetryableInterruption(error);
}

} // namespace

UpdateDownloader::UpdateDownloader(QObject *parent, const DownloadPolicy &policy)
    : QObject(parent),
      m_network(new QNetworkAccessManager(this)),
      m_policy(policy)
{
}

UpdateDownloader::~UpdateDownloader()
{
  cleanup();
}

bool UpdateDownloader::isAllowedDownloadUrl(const QUrl &url) const
{
  return url.scheme() == m_policy.scheme && url.host() == m_policy.host && url.userInfo().isEmpty() &&
         (m_policy.scheme != QLatin1String("https") || url.port(443) == 443) &&
         url.path().startsWith(m_policy.pathPrefix);
}

QString UpdateDownloader::safeFileName(const QString &name)
{
  const auto baseName = QFileInfo(name).fileName();
  if (baseName.isEmpty() || baseName == QLatin1String(".") || baseName == QLatin1String("..")) {
    return {};
  }
  return baseName;
}

void UpdateDownloader::start(const UpdateAsset &asset, const QString &directory)
{
  cleanup();

  if (!isAllowedDownloadUrl(asset.url)) {
    Q_EMIT failed(tr("Refusing to download a package outside this repository."));
    return;
  }
  if (!kSha256Pattern.match(asset.sha256).hasMatch()) {
    Q_EMIT failed(tr("Refusing to download a package without a SHA-256 digest."));
    return;
  }
  if (asset.size > kMaxPackageSize) {
    Q_EMIT failed(tr("Update package is larger than the allowed limit."));
    return;
  }

  const auto fileName = safeFileName(asset.name);
  if (fileName.isEmpty()) {
    Q_EMIT failed(tr("Update package has an unsafe file name."));
    return;
  }

  m_asset = asset;
  m_path = QDir(directory).filePath(fileName);
  m_received = 0;
  m_completed = false;
  m_singleRetryUsed = false;
  m_usingAssetApi = false;
  m_assetApiUrl = QUrl();
  if (asset.githubId > 0 && asset.size > 0 && !m_policy.assetApiRoot.isEmpty()) {
    m_assetApiUrl = m_policy.assetApiRoot.resolved(QUrl(QString::number(asset.githubId)));
  }
  m_hash.reset();

  m_file = std::make_unique<QFile>(m_path);
  if (!m_file->open(QIODevice::ReadWrite | QIODevice::Truncate)) {
    QString detail;
    if (!QDir(directory).exists()) {
      detail = tr("The download folder does not exist.");
    } else if (m_file->error() == QFileDevice::PermissionsError) {
      detail = tr("Check that you have permission to write to the download folder.");
    } else {
      detail = tr("A file system error occurred (code %1).").arg(m_file->error());
    }
    m_file.reset();
    m_path.clear();
    Q_EMIT failed(tr("Could not create the update file: %1").arg(detail));
    return;
  }

  if (asset.size >= kParallelThreshold)
    startRanges();
  else
    startSingleDownload();
}

void UpdateDownloader::startSingleDownload()
{
  QNetworkRequest request(m_usingAssetApi ? m_assetApiUrl : m_asset.url);
  if (m_usingAssetApi) {
    request.setRawHeader("Accept", "application/octet-stream");
    request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
  }
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
  request.setTransferTimeout(m_policy.singleRequestTimeoutMs);
#endif

  auto *reply = startRequest(request);
  m_reply = reply;
  if (!m_usingAssetApi && !m_assetApiUrl.isEmpty()) {
    QTimer::singleShot(m_policy.firstByteTimeoutMs, reply, [this, reply] {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      if (m_reply == reply && reply->isRunning() && m_received == 0 && status < 400 &&
          reply->error() == QNetworkReply::NoError)
        tryAssetApi();
    });
  }
  // Capture the reply so an aborted or superseded download cannot handle the
  // bytes of a newer one.
  connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
    if (m_reply != reply || m_file == nullptr) {
      return;
    }
    const auto chunk = reply->readAll();
    m_received += chunk.size();
    if (m_received > kMaxPackageSize) {
      cleanup();
      Q_EMIT failed(tr("Update package is larger than the allowed limit."));
      return;
    }
    if (m_asset.size > 0 && m_received > m_asset.size) {
      cleanup();
      Q_EMIT failed(tr("Update package size does not match the release metadata."));
      return;
    }
    m_hash.addData(chunk);
    if (m_file->write(chunk) != chunk.size()) {
      cleanup();
      Q_EMIT failed(tr("Could not finish writing the update file."));
      return;
    }
    Q_EMIT progress(m_received, m_asset.size);
  });
  connect(reply, &QNetworkReply::finished, this, [this, reply]() {
    if (m_reply != reply) {
      return;
    }
    finishDownload();
  });
}

void UpdateDownloader::startRanges()
{
  m_ranges.reserve(kRangeCount);
  for (int index = 0; index < kRangeCount; ++index) {
    const auto first = m_asset.size * index / kRangeCount;
    const auto last = m_asset.size * (index + 1) / kRangeCount - 1;
    QNetworkRequest request(m_asset.url);
    request.setRawHeader("Accept-Encoding", "identity");
    request.setRawHeader("Range", "bytes=" + QByteArray::number(first) + '-' + QByteArray::number(last));
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(15000);
#endif

    auto *reply = startRequest(request);
    reply->setReadBufferSize(64 * 1024);
    m_ranges.append({reply, first, last, 0});
    connect(reply, &QNetworkReply::readyRead, this, [this, index] {
      if (readRange(m_ranges[index]))
        Q_EMIT progress(m_received, m_asset.size);
    });
    connect(reply, &QNetworkReply::finished, this, [this, index] { finishRange(m_ranges[index]); });
  }
}

QNetworkReply *UpdateDownloader::startRequest(QNetworkRequest request)
{
  // Keep independent range connections and avoid Qt's HTTP/2 TLS shutdown path
  // when a package is fetched as a single request or after falling back.
  request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
  request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Synergy-UpdateDownloader"));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
  auto *reply = m_network->get(request);
  connect(reply, &QNetworkReply::redirected, this, [this, reply](const QUrl &url) {
    const auto target = reply->url().resolved(url);
    const bool sameRepository = isAllowedDownloadUrl(target) && sameOrigin(target, m_asset.url);
    const bool releaseCdn = target.userInfo().isEmpty() && sameOrigin(target, m_policy.releaseContentOrigin);
    if (sameRepository || releaseCdn) {
      Q_EMIT reply->redirectAllowed();
      return;
    }
    cleanup();
    Q_EMIT failed(tr("Refusing to download a package outside this repository."));
  });
  return reply;
}

bool UpdateDownloader::readRange(Range &range)
{
  auto *reply = range.reply;
  const auto expectedRange = "bytes " + QByteArray::number(range.first) + '-' + QByteArray::number(range.last) + '/' +
                             QByteArray::number(m_asset.size);
  if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 206 ||
      reply->rawHeader("Content-Range") != expectedRange) {
    fallBackToSingleDownload();
    return false;
  }
  if (reply->bytesAvailable() == 0)
    return true;
  const auto chunk = reply->readAll();
  if (chunk.size() > range.last - range.first + 1 - range.received || !m_file->seek(range.first + range.received) ||
      m_file->write(chunk) != chunk.size()) {
    fallBackToSingleDownload();
    return false;
  }
  range.received += chunk.size();
  m_received += chunk.size();
  return true;
}

void UpdateDownloader::finishRange(Range &range)
{
  auto *reply = range.reply;
  if (reply->error() != QNetworkReply::NoError) {
    if (!mayTryAlternateSource(*reply) || !tryAssetApi())
      fallBackToSingleDownload();
    return;
  }
  if (!readRange(range))
    return;
  if (range.received != range.last - range.first + 1) {
    fallBackToSingleDownload();
    return;
  }
  range.reply = nullptr;
  reply->deleteLater();
  for (const auto &part : std::as_const(m_ranges)) {
    if (part.reply != nullptr)
      return;
  }
  m_ranges.clear();
  if (!m_file->flush() || !m_file->seek(0) || !m_hash.addData(m_file.get())) {
    cleanup();
    Q_EMIT failed(tr("Could not finish writing the update file."));
    return;
  }
  completeDownload();
}

void UpdateDownloader::fallBackToSingleDownload()
{
  abortRanges();
  restartSingleDownload();
}

void UpdateDownloader::restartSingleDownload()
{
  m_received = 0;
  if (!m_file->resize(0) || !m_file->seek(0)) {
    cleanup();
    Q_EMIT failed(tr("Could not finish writing the update file."));
    return;
  }
  m_hash.reset();
  startSingleDownload();
  Q_EMIT progress(0, m_asset.size);
}

bool UpdateDownloader::tryAssetApi()
{
  if (m_assetApiUrl.isEmpty() || m_usingAssetApi)
    return false;
  m_usingAssetApi = true;
  m_singleRetryUsed = true;
  abortRanges();
  abortSingleRequest();
  const QPointer<UpdateDownloader> alive(this);
  restartSingleDownload();
  if (alive && m_usingAssetApi && m_reply)
    Q_EMIT usingAlternateSource();
  return true;
}

void UpdateDownloader::abortSingleRequest()
{
  if (auto *reply = std::exchange(m_reply, nullptr)) {
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
  }
}

void UpdateDownloader::abortRanges()
{
  for (const auto &range : std::as_const(m_ranges)) {
    if (range.reply != nullptr) {
      range.reply->disconnect(this);
      range.reply->abort();
      range.reply->deleteLater();
    }
  }
  m_ranges.clear();
}

void UpdateDownloader::finishDownload()
{
  auto *reply = m_reply;
  if (reply == nullptr) {
    return;
  }
  m_reply = nullptr;
  reply->deleteLater();

  if (reply->error() != QNetworkReply::NoError) {
    if (mayTryAlternateSource(*reply) && tryAssetApi())
      return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!m_singleRetryUsed && isRetryableInterruption(reply->error()) && status < 400) {
      m_singleRetryUsed = true;
      restartSingleDownload();
      return;
    }
    const auto reason = tr("Could not download the update: %1").arg(updateNetworkError(*reply));
    cleanup();
    Q_EMIT failed(reason);
    return;
  }

  if (m_file == nullptr || !m_file->flush()) {
    cleanup();
    Q_EMIT failed(tr("Could not finish writing the update file."));
    return;
  }
  completeDownload();
}

void UpdateDownloader::completeDownload()
{
  m_file->close();

  if (m_asset.size > 0 && m_received != m_asset.size) {
    cleanup();
    Q_EMIT failed(tr("Update package size does not match the release metadata."));
    return;
  }

  if (m_hash.result().toHex() != m_asset.sha256) {
    cleanup();
    Q_EMIT failed(tr("Update package failed SHA-256 verification."));
    return;
  }

  m_completed = true;
  const auto path = m_path;
  m_file.reset();
  Q_EMIT finished(path);
}

void UpdateDownloader::cleanup()
{
  abortRanges();
  abortSingleRequest();
  if (m_file != nullptr) {
    m_file->close();
    m_file.reset();
  }
  if (!m_completed && !m_path.isEmpty()) {
    QFile::remove(m_path);
  }
}

} // namespace synergy::gui::update
