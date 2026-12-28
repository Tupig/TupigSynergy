/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2015 - 2016 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "SecureSocket.h"
#include "SecureUtils.h"
#include "net/TlsPolicy.h"

#include "arch/ArchException.h"
#include "base/IEventQueue.h"
#include "base/Log.h"
#include "base/mt/Lock.h"
#include "ipc/CoreIpc.h"
#include "net/FingerprintDatabase.h"
#include "net/SocketException.h"
#include "net/TCPSocket.h"
#include "net/TSocketMultiplexerMethodJob.h"
#include <net/SslLogger.h>

#include <QFile>
#include <QString>

#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <openssl/err.h>
#include <openssl/ssl.h>

// SSL_OP_IGNORE_UNEXPECTED_EOF 从 OpenSSL 3.0 开始提供；旧版本默认就是这种行为。
#ifndef SSL_OP_IGNORE_UNEXPECTED_EOF
#define SSL_OP_IGNORE_UNEXPECTED_EOF 0
#endif

//
// SecureSocket
//

struct Ssl
{
  SSL_CTX *m_context = nullptr;
  SSL *m_ssl = nullptr;
};

/**
 * @brief 用于 TLS 对端身份验证的 OpenSSL 证书验证回调。
 *
 * OpenSSL 在 TLS 握手时调用此回调验证对端证书。它会替代默认的证书链验证
 * （SSL_CTX_set_cert_verify_callback 覆盖 X509_verify_cert），因此这里不会检查
 * 证书链、有效期或基本约束。握手后只通过 TOFU 指纹数据库建立信任
 * （TOFU：首次使用时信任，见 verifyCertFingerprint）。
 *
 * 此回调只执行以下检查：
 * - 检查 RSA 密钥长度（至少 2048 位）
 * - 拒绝空证书
 *
 * @param store_ctx OpenSSL X509 证书存储上下文
 * @param arg 用户数据（未使用，留待以后使用）
 * @return 证书通过密钥长度检查时返回 1，验证失败时返回 0
 *
 * @note 这里取代了之前始终返回 1 的 verifyIgnoreCertCallback，
 * 后者实际上绕过了所有 TLS 证书验证。
 *
 * @since v1.22.0
 */
static int verifyCertificateCallback(X509_STORE_CTX *store_ctx, void * /* arg */)
{
  // 此回调替代证书链验证器。current_cert 是遍历错误时的游标，
  // 此处可能为空；get0_cert 指向正在验证的对端。
  X509 *cert = X509_STORE_CTX_get0_cert(store_ctx);
  if (cert == nullptr) {
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "tls verification failed: no certificate in context"));
    X509_STORE_CTX_set_error(store_ctx, X509_V_ERR_CERT_NOT_YET_VALID);
    return 0;
  }

  // 从存储上下文获取错误码（由之前的验证步骤设置）
  int error = X509_STORE_CTX_get_error(store_ctx);

  // 如果证书链验证已有错误，检查是否可以接受
  if (error != X509_V_OK) {
    // 记录具体的验证错误
    const char *errorString = X509_verify_cert_error_string(error);
    LOG_WARN("tls certificate verification error: %s", errorString);

    // 只要出现验证错误就拒绝证书
    return 0;
  }

  // 执行额外验证：检查 RSA 密钥长度
  EVP_PKEY *pkey = X509_get0_pubkey(cert);
  if (pkey != nullptr && EVP_PKEY_id(pkey) == EVP_PKEY_RSA) {
    int keyBits = EVP_PKEY_bits(pkey);
    if (keyBits < kMinimumRsaBits) {
      LOG_WARN("tls certificate rejected: RSA key too small (%d bits, minimum %d)", keyBits, kMinimumRsaBits);
      X509_STORE_CTX_set_error(store_ctx, X509_V_ERR_CERT_REJECTED);
      return 0;
    }
  }

  // 记录验证成功
  char subject[256] = {};
  X509_NAME_oneline(X509_get_subject_name(cert), subject, sizeof(subject));
  LOG_DEBUG("tls certificate verification passed for: %s", subject);

  return 1;
}

SecureSocket::SecureSocket(
    IEventQueue *events, SocketMultiplexer *socketMultiplexer, IArchNetwork::AddressFamily family,
    SecurityLevel securityLevel, const TlsConfig &tlsConfig
)
    : TCPSocket(events, socketMultiplexer, family),
      m_securityLevel{securityLevel},
      m_tlsConfig(tlsConfig)
{
  // 不做任何事
}

SecureSocket::SecureSocket(
    IEventQueue *events, SocketMultiplexer *socketMultiplexer, ArchSocket socket, SecurityLevel securityLevel,
    const TlsConfig &tlsConfig
)
    : TCPSocket(events, socketMultiplexer, socket),
      m_securityLevel{securityLevel},
      m_tlsConfig(tlsConfig)
{
  // 不做任何事
}

SecureSocket::~SecureSocket()
{
  freeSSL();
  free(m_writeBuffer);
}

void SecureSocket::close()
{
  freeSSL();
  TCPSocket::close();
}

void SecureSocket::connect(const NetworkAddress &addr)
{
  {
    Lock lock(&getMutex());
    m_connectFailureReported = false;
  }
  getEvents()->addHandler(EventTypes::DataSocketConnected, getEventTarget(), [this](const auto &e) {
    handleTCPConnected(e);
  });
  TCPSocket::connect(addr);
}

ISocketMultiplexerJob *SecureSocket::newJob()
{
  // TCP 连接建立后，SecureSocket 会接收连接事件并执行 secureConnect。
  // 但必须确保多路复用器（一个线程同时盯着多个套接字）有任务能检测到该连接。
  if (isConnected() && !m_secureReady) {
    if (m_ssl && m_ssl->m_ssl) {
      // 正在进行加密握手
      return new TSocketMultiplexerMethodJob<SecureSocket>(
          this, &SecureSocket::serviceConnect, getSocket(), isReadable(), isWritable()
      );
    }
    return nullptr;
  }

  return TCPSocket::newJob();
}

void SecureSocket::secureConnect()
{
  setJob(new TSocketMultiplexerMethodJob<SecureSocket>(
      this, &SecureSocket::serviceConnect, getSocket(), isReadable(), isWritable()
  ));
}

void SecureSocket::secureAccept()
{
  setJob(new TSocketMultiplexerMethodJob<SecureSocket>(
      this, &SecureSocket::serviceAccept, getSocket(), isReadable(), isWritable()
  ));
}

TCPSocket::JobResult SecureSocket::doRead()
{
  using enum JobResult;
  const auto bufferSize = static_cast<int>(m_readBuffer.size());
  memset(m_readBuffer.data(), 0, m_readBuffer.size());
  int bytesRead = 0;
  int status = 0;

  if (isSecureReady()) {
    status = secureRead(m_readBuffer.data(), bufferSize, bytesRead);
    if (status < 0) {
      return Break;
    } else if (status == 0) {
      return New;
    }
  } else {
    return Retry;
  }

  if (bytesRead > 0) {
    bool wasEmpty = (m_inputBuffer.getSize() == 0);

    // 尽可能多地读取，到达高水位时暂停，防止恶意或停滞的对端让缓冲无限增长。
    // 消费方读完缓冲后会重新启用读取，见 TCPSocket::read。
    do {
      m_inputBuffer.write(m_readBuffer.data(), bytesRead);

      if (m_inputBuffer.getSize() >= s_inputBufferHighWater) {
        m_readPaused = true;
        break;
      }

      status = secureRead(m_readBuffer.data(), bufferSize, bytesRead);
      if (status < 0) {
        return Break;
      }
    } while (bytesRead > 0 || status > 0);

    // 如果输入缓冲原本为空，发送输入就绪事件
    if (wasEmpty) {
      sendEvent(EventTypes::StreamInputReady);
    }

    if (m_readPaused) {
      return New;
    }
  } else {
    // 远端流的写入端已挂断，因此本端输入已关闭；
    // 但缓冲里还有数据要读，不要清空。
    sendEvent(EventTypes::StreamInputShutdown);
    if (!isWritable() && m_inputBuffer.getSize() == 0) {
      sendEvent(EventTypes::SocketDisconnected);
      setConnected(false);
    }
    setReadable(false);
    return New;
  }

  return Retry;
}

TCPSocket::JobResult SecureSocket::doWrite()
{
  using enum JobResult;

  // 写入数据
  int bufferSize = 0;
  int bytesWrote = 0;
  int status = 0;

  if (m_writeRetry) {
    bufferSize = m_writeRetrySize;
  } else {
    bufferSize = m_outputBuffer.getSize();
    if (bufferSize != 0) {
      if (bufferSize > m_writeBufferSize) {
        void *newBuffer = realloc(m_writeBuffer, bufferSize);
        if (newBuffer == nullptr) {
          LOG_ERR("secure write buffer allocation failed (%d bytes)", bufferSize);
          return Break;
        }
        m_writeBuffer = newBuffer;
        m_writeBufferSize = bufferSize;
      }
      memcpy(m_writeBuffer, m_outputBuffer.peek(bufferSize), bufferSize);
    }
  }

  if (bufferSize == 0) {
    return Retry;
  }

  if (isSecureReady()) {
    status = secureWrite(m_writeBuffer, bufferSize, bytesWrote);
    if (status > 0) {
      m_writeRetry = false;
    } else if (status < 0) {
      return Break;
    } else if (status == 0) {
      m_writeRetry = true;
      m_writeRetrySize = bufferSize;
      return New;
    }
  } else {
    return Retry;
  }

  if (bytesWrote > 0) {
    discardWrittenData(bytesWrote);
    return New;
  }

  return Retry;
}

int SecureSocket::secureRead(void *buffer, int size, int &read)
{
  std::scoped_lock ssl_lock{ssl_mutex_};

  if (m_ssl->m_ssl != nullptr) {
    LOG_VERBOSE("reading secure socket");
    read = SSL_read(m_ssl->m_ssl, buffer, size);

    int retry = 0;

    // 检查结果；发生致命错误时会清理连接
    checkResult(read, retry);

    if (retry) {
      return 0;
    }

    if (isFatal()) {
      return -1;
    }
  }
  // 根据 SSL 规范，读取字节数不能为负且不能带有 SSL_get_error() 错误码。
  // 如果发生这种情况，本身就是错误，交给父类处理。
  return read;
}

int SecureSocket::secureWrite(const void *buffer, int size, int &wrote)
{
  std::scoped_lock ssl_lock{ssl_mutex_};

  if (m_ssl->m_ssl != nullptr) {
    LOG_VERBOSE("writing secure socket: %p", this);

    wrote = SSL_write(m_ssl->m_ssl, buffer, size);

    int retry = 0;

    // 检查结果；发生致命错误时会清理连接
    checkResult(wrote, retry);

    if (retry) {
      return 0;
    }

    if (isFatal()) {
      return -1;
    }
  }
  // 根据 SSL 规范，r 不能为负且不能带有 SSL_get_error() 错误码。
  // 如果发生这种情况，本身就是错误，交给父类处理。
  return wrote;
}

bool SecureSocket::isSecureReady() const
{
  return m_secureReady;
}

void SecureSocket::initSsl(bool server)
{
  std::scoped_lock ssl_lock{ssl_mutex_};

  m_ssl = std::make_unique<Ssl>();

  initContext(server);
}

bool SecureSocket::loadCertificate(const QString &filename)
{
  std::scoped_lock ssl_lock{ssl_mutex_};

  if (filename.isEmpty()) {
    SslLogger::logError("tls certificate is not specified");
    return false;
  }

  if (!QFile::exists(filename)) {
    std::string errorMsg("tls certificate doesn't exist: ");
    errorMsg.append(filename.toStdString());
    SslLogger::logError(errorMsg);
    return false;
  }

  const auto fName = filename.toStdString();

  if (SSL_CTX_use_certificate_file(m_ssl->m_context, fName.c_str(), SSL_FILETYPE_PEM) <= 0) {
    SslLogger::logError("could not use tls certificate");
    return false;
  }

  if (SSL_CTX_use_PrivateKey_file(m_ssl->m_context, fName.c_str(), SSL_FILETYPE_PEM) <= 0) {
    SslLogger::logError("could not use tls private key");
    return false;
  }

  if (!SSL_CTX_check_private_key(m_ssl->m_context)) {
    SslLogger::logError("could not verify tls private key");
    return false;
  }

  return true;
}

void SecureSocket::initContext(bool server)
{
  SSL_library_init();

  const SSL_METHOD *method;

  // 加载并注册所有加密算法等
  OpenSSL_add_all_algorithms();

  // 加载所有错误消息
  SSL_load_error_strings();
  SslLogger::logSecureLibInfo();

  if (server) {
    method = SSLv23_server_method();
  } else {
    method = SSLv23_client_method();
  }

  // 根据 method 创建新上下文
  const auto *m = const_cast<SSL_METHOD *>(method);
  m_ssl->m_context = SSL_CTX_new(m);
  if (m_ssl->m_context == nullptr) {
    SslLogger::logError();
    throw SocketException(QStringLiteral("SSL_CTX_new failed"));
  }

  // 禁用 TLSv1.2 之前的所有版本，因为这些版本存在已知漏洞。
  SSL_CTX_set_options(
      m_ssl->m_context,
      SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_TLSv1 | SSL_OP_NO_TLSv1_1 | SSL_OP_IGNORE_UNEXPECTED_EOF
  );

  if (tlsRequiresPeerCertificate(m_securityLevel)) {
    // 请求对端证书。set_cert_verify_callback 会替代 X509_verify_cert，
    // 因此此回调不检查证书链、有效期或基本约束，只拒绝空证书及不足 2048 位的 RSA 密钥。
    // 信任由 TOFU 指纹数据库决定，在 secureAccept/secureConnect 握手后检查。
    SSL_CTX_set_verify(m_ssl->m_context, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr);
    SSL_CTX_set_cert_verify_callback(m_ssl->m_context, verifyCertificateCallback, nullptr);
  }
}

void SecureSocket::createSSL()
{
  // 这里假定只需要一个实例
  // 用上下文创建新的 SSL 状态
  if (m_ssl->m_ssl == nullptr) {
    if (m_ssl->m_context == nullptr) {
      SslLogger::logError("SSL context is null, cannot create SSL");
      throw SocketException(QStringLiteral("SSL context not initialized"));
    }
    m_ssl->m_ssl = SSL_new(m_ssl->m_context);
    if (m_ssl->m_ssl == nullptr) {
      SslLogger::logError();
      throw SocketException(QStringLiteral("SSL_new failed"));
    }
  }
}

void SecureSocket::freeSSL()
{
  // 获取 ssl_mutex_ 前先等待回调结束：回调可能已持有执行锁并即将进入 SSL。
  // 重复移除是安全的。
  setJob(nullptr);
  std::scoped_lock ssl_lock{ssl_mutex_};

  isFatal(true);
  m_secureReady = false;
  if (m_ssl) {
    if (m_ssl->m_ssl != nullptr) {
      SSL_set_quiet_shutdown(m_ssl->m_ssl, 1);
      SSL_shutdown(m_ssl->m_ssl);

      SSL_free(m_ssl->m_ssl);
      m_ssl->m_ssl = nullptr;
    }
    if (m_ssl->m_context != nullptr) {
      SSL_CTX_free(m_ssl->m_context);
      m_ssl->m_context = nullptr;
    }
    m_ssl = nullptr;
  }
}

int SecureSocket::secureAccept(int socket)
{
  std::scoped_lock ssl_lock{ssl_mutex_};

  createSSL();

  // 将连接套接字设到 SSL 状态中
  SSL_set_fd(m_ssl->m_ssl, socket);

  LOG_VERBOSE("accepting secure socket");
  int r = SSL_accept(m_ssl->m_ssl);

  int retry = 0;

  checkResult(r, retry);

  if (isFatal()) {
    // 这里不能阻塞，因为此线程负责所有已连接的套接字。
    // 以前休眠 1 秒会让失败的握手对所有客户端造成拒绝服务。
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "failed to accept secure socket"));
    m_secureReady = false;
    retry = 0;
    return -1; // 失败
  }

  // 如果不是致命错误且无需重试，状态正常
  if (retry == 0) {
    if (m_securityLevel == SecurityLevel::PeerAuth &&
        !verifyCertFingerprint(QString::fromStdString(m_tlsConfig.trustedClientsDbPath))) {
      retry = 0;
      disconnect();
      return -1; // 失败
    }
    m_secureReady = true;
    LOG_INFO(QT_TRANSLATE_NOOP("EngineLogMessages", "accepted secure socket"));
    SslLogger::logSecureCipherInfo(m_ssl->m_ssl);
    SslLogger::logSecureConnectInfo(m_ssl->m_ssl);
    return 1;
  }

  // 如果不是致命错误但需要重试，则尚未就绪，返回重试状态
  if (retry > 0) {
    LOG_VERBOSE("retry accepting secure socket");
    m_secureReady = false;
    return 0;
  }

  // 这里没有正常状态
  LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "unexpected state attempting to accept connection"));
  return -1; // 失败
}

int SecureSocket::secureConnect(int socket, const char *&failure)
{
  if (!loadCertificate(QString::fromStdString(m_tlsConfig.certificatePath))) {
    failure = QT_TRANSLATE_NOOP("EngineLogMessages", "could not load client certificates");
    LOG_ERR("%s", failure);
    disconnect();
    return -1;
  }

  std::scoped_lock ssl_lock{ssl_mutex_};

  createSSL();

  // 关联套接字描述符
  SSL_set_fd(m_ssl->m_ssl, socket);

  LOG_VERBOSE("connecting secure socket");

  // 这里刻意不验证主机名：自签名证书共用固定的通用名称，匹配主机名不能证明任何事。
  // 信任由 TOFU 指纹数据库决定，下面会用接收的证书进行检查。
  // （以前调用 SSL_set1_host 时使用了本机名，不但名称错误，
  // 而且自定义验证回调替代了 X509_verify_cert，这样做也不会生效。）
  int r = SSL_connect(m_ssl->m_ssl);

  int retry = 0;

  checkResult(r, retry);

  if (isFatal()) {
    failure = QT_TRANSLATE_NOOP("EngineLogMessages", "failed to connect secure socket");
    LOG_ERR("%s", failure);
    retry = 0;
    return -1;
  }

  // 如果需要重试，则尚未就绪，返回 0
  if (retry > 0) {
    LOG_VERBOSE("retry connect secure socket");
    m_secureReady = false;
    return 0;
  }

  retry = 0;
  // TLS 完成不代表可以放行：向调用方提供就绪的套接字前先验证对端。
  if (verifyCertFingerprint(QString::fromStdString(m_tlsConfig.trustedServersDbPath))) {
    LOG_INFO(QT_TRANSLATE_NOOP("EngineLogMessages", "connected to secure socket"));
    if (!showCertificate()) {
      failure = QT_TRANSLATE_NOOP("EngineLogMessages", "failed to verify server certificate fingerprint");
      disconnect();
      return -1; // 证书验证失败
    }
  } else {
    failure = QT_TRANSLATE_NOOP("EngineLogMessages", "failed to verify server certificate fingerprint");
    LOG_ERR("%s", failure);
    disconnect();
    return -1; // 指纹验证失败
  }
  m_secureReady = true;
  LOG_VERBOSE("connected secure socket");
  SslLogger::logSecureCipherInfo(m_ssl->m_ssl);
  SslLogger::logSecureConnectInfo(m_ssl->m_ssl);
  return 1;
}

bool SecureSocket::showCertificate() const
{
  X509 *cert;
  char *line;

  // 获取服务器证书
  cert = SSL_get_peer_certificate(m_ssl->m_ssl);
  if (cert != nullptr) {
    line = X509_NAME_oneline(X509_get_subject_name(cert), nullptr, 0);
    LOG_INFO("server tls certificate info: %s", line);
    OPENSSL_free(line);
    X509_free(cert);
  } else {
    SslLogger::logError("server has no tls certificate");
    return false;
  }

  return true;
}

void SecureSocket::checkResult(int status, int &retry)
{
  // SSL 错误有些特殊，“want”类错误是正常情况，应当重试。
  switch (auto errorCode = SSL_get_error(m_ssl->m_ssl, status); errorCode) {
  case SSL_ERROR_NONE:
    retry = 0;
    // 操作完成
    break;

  case SSL_ERROR_ZERO_RETURN:
    // 连接已关闭
    isFatal(true);
    LOG_DEBUG("tls connection closed");
    break;

  case SSL_ERROR_WANT_READ:
    setReadable(true);
    retry++;
    LOG_VERBOSE("want to read, error=%d, attempt=%d", errorCode, retry);
    break;

  case SSL_ERROR_WANT_WRITE:
    // 必须确保套接字被标记为可写，让即将进行的轮询能在可写时触发。
    setWritable(true);
    retry++;
    LOG_VERBOSE("want to write, error=%d, attempt=%d", errorCode, retry);
    break;

  case SSL_ERROR_WANT_CONNECT:
    retry++;
    LOG_VERBOSE("want to connect, error=%d, attempt=%d", errorCode, retry);
    break;

  case SSL_ERROR_WANT_ACCEPT:
    retry++;
    LOG_VERBOSE("want to accept, error=%d, attempt=%d", errorCode, retry);
    break;

  case SSL_ERROR_SYSCALL:
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "tls error occurred (system call failure)"));
    if (ERR_peek_error() == 0) {
      if (status == 0) {
        LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "eof violates tls protocol"));
      } else if (status == -1) {
        // 底层套接字 I/O 报告了错误
        try {
          ARCH->throwErrorOnSocket(getSocket());
        } catch (ArchNetworkException &e) {
          LOG_ERR("%s", e.what());
        }
      }
    }

    isFatal(true);
    break;

  case SSL_ERROR_SSL:
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "tls error occurred (generic failure)"));
    isFatal(true);
    break;

  default:
    LOG_ERR(QT_TRANSLATE_NOOP("EngineLogMessages", "tls error occurred (unknown failure)"));
    isFatal(true);
    break;
  }

  if (isFatal()) {
    retry = 0;
    SslLogger::logError();
    disconnect();
  }
}

void SecureSocket::disconnect()
{
  m_secureReady = false;
  using enum EventTypes;
  sendEvent(SocketDisconnected);
  sendEvent(StreamInputShutdown);
}

bool SecureSocket::verifyCertFingerprint(const QString &FingerprintDatabasePath) const
{
  const auto cert = SSL_get_peer_certificate(m_ssl->m_ssl);
  const auto sha256 = synergy::sslCertFingerprint(cert, QCryptographicHash::Sha256);

  if (cert)
    X509_free(cert);

  if (!sha256.isValid())
    return false;

  return fingerprintIsTrusted(sha256, FingerprintDatabasePath);
}

ISocketMultiplexerJob *SecureSocket::serviceConnect(ISocketMultiplexerJob *const, bool, bool, bool)
{
  Lock lock(&getMutex());

  if (m_connectFailureReported)
    return nullptr;

  // 重置标志，让 checkResult 根据 SSL 的需要重新设置
  setReadable(false);
  setWritable(false);

  int status = 0;
  const char *failure = nullptr;
#if defined(Q_OS_WIN)
  status = secureConnect(static_cast<int>(getSocket()->m_socket), failure);
#else
  status = secureConnect(getSocket()->m_fd, failure);
#endif

  // 如果 status < 0，说明发生错误
  if (status < 0) {
    m_connectFailureReported = true;
    // 保留原有顺序，让断开通知先于最终事件发出，
    // 以便 Client 通过现有的失败处理器清理流。
    sendConnectionFailedEvent(failure);
    return nullptr;
  }

  // 如果 status > 0，说明成功
  if (status > 0) {
    setReadable(true);
    setWritable(true);
    sendEvent(EventTypes::DataSocketSecureConnected);
    return newJob();
  }

  // 需要重试，确保轮询所需状态。
  // 如果 checkResult 没有设置任何状态，默认沿用之前的操作。
  if (!isReadable() && !isWritable()) {
    setWritable(true);
  }

  return new TSocketMultiplexerMethodJob<SecureSocket>(
      this, &SecureSocket::serviceConnect, getSocket(), isReadable(), isWritable()
  );
}

ISocketMultiplexerJob *SecureSocket::serviceAccept(ISocketMultiplexerJob *const, bool, bool, bool)
{
  Lock lock(&getMutex());

  // 重置标志，让 checkResult 根据 SSL 的需要重新设置
  setReadable(false);
  setWritable(false);

  int status = 0;
#if defined(Q_OS_WIN)
  status = secureAccept(static_cast<int>(getSocket()->m_socket));
#else
  status = secureAccept(getSocket()->m_fd);
#endif
  // 如果 status < 0，说明发生错误
  if (status < 0) {
    sendEvent(EventTypes::ClientListenerDisconnectedOnAccept);
    return nullptr;
  }

  // 如果 status > 0，说明成功
  if (status > 0) {
    setReadable(true);
    setWritable(true);
    sendEvent(EventTypes::ClientListenerAccepted);
    return newJob();
  }

  // 需要重试，确保轮询所需状态。
  if (!isReadable() && !isWritable()) {
    setReadable(true);
  }

  return new TSocketMultiplexerMethodJob<SecureSocket>(
      this, &SecureSocket::serviceAccept, getSocket(), isReadable(), isWritable()
  );
}

void SecureSocket::handleTCPConnected(const Event &)
{
  if (getSocket() == nullptr) {
    LOG_DEBUG("disregarding stale connect event");
    return;
  }
  secureConnect();
}
