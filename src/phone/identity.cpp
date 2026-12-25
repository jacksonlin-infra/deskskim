// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "identity.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <memory>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#endif

#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

namespace deskskim::phone {
namespace {
constexpr int validDays = 365;
constexpr int renewDays = 30;

template <auto Free> struct Deleter
{
  template <class T> void operator()(T *value) const
  {
    Free(value);
  }
};
using Key = std::unique_ptr<EVP_PKEY, Deleter<EVP_PKEY_free>>;
using Certificate = std::unique_ptr<X509, Deleter<X509_free>>;
using Number = std::unique_ptr<BIGNUM, Deleter<BN_free>>;
using Memory = std::unique_ptr<BIO, Deleter<BIO_free_all>>;

bool extend(X509 *certificate, int kind, const QByteArray &value)
{
  X509V3_CTX context;
  X509V3_set_ctx_nodb(&context);
  X509V3_set_ctx(&context, certificate, certificate, nullptr, nullptr, 0);
  auto *extension = X509V3_EXT_conf_nid(nullptr, &context, kind, value.constData());
  const bool added = extension && X509_add_ext(certificate, extension, -1) == 1;
  X509_EXTENSION_free(extension);
  return added;
}

QByteArray createIdentity(const QHostAddress &address)
{
  const Key key(EVP_EC_gen("P-256"));
  const Certificate certificate(X509_new());
  const Number serial(BN_new());
  const Memory output(BIO_new(BIO_s_mem()));
  if (!key || !certificate || !serial || !output)
    return {};
  // Browsers reject a new certificate that repeats the serial number of an old one with the same name.
  if (BN_rand(serial.get(), 120, BN_RAND_TOP_ONE, BN_RAND_BOTTOM_ANY) != 1 ||
      !BN_to_ASN1_INTEGER(serial.get(), X509_get_serialNumber(certificate.get())) ||
      X509_set_version(certificate.get(), 2) != 1 ||
      !X509_gmtime_adj(X509_getm_notBefore(certificate.get()), -24 * 3600) ||
      !X509_gmtime_adj(X509_getm_notAfter(certificate.get()), validDays * 24L * 3600) ||
      X509_set_pubkey(certificate.get(), key.get()) != 1)
    return {};
  std::unique_ptr<X509_NAME, Deleter<X509_NAME_free>> name(X509_NAME_new());
  if (!name ||
      X509_NAME_add_entry_by_txt(name.get(), "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("DeskSkim"),
                                 -1, -1, 0) != 1 ||
      X509_set_subject_name(certificate.get(), name.get()) != 1 ||
      X509_set_issuer_name(certificate.get(), name.get()) != 1 ||
      !extend(certificate.get(), NID_basic_constraints, "critical,CA:FALSE") ||
      !extend(certificate.get(), NID_key_usage, "critical,digitalSignature") ||
      !extend(certificate.get(), NID_ext_key_usage, "serverAuth") ||
      !extend(certificate.get(), NID_subject_alt_name, "IP:" + address.toString().toLatin1()) ||
      X509_sign(certificate.get(), key.get(), EVP_sha256()) == 0 ||
      PEM_write_bio_PrivateKey(output.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1 ||
      PEM_write_bio_X509(output.get(), certificate.get()) != 1)
    return {};
  char *data = nullptr;
  const auto size = BIO_get_mem_data(output.get(), &data);
  return QByteArray(data, size);
}

#ifdef Q_OS_WIN
// Full control for this user and the system, nothing for anyone else, inherited by every file in the folder.
bool restrictFolder(const QString &path)
{
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    return false;
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  QByteArray buffer(size, '\0');
  const bool known = GetTokenInformation(token, TokenUser, buffer.data(), size, &size);
  CloseHandle(token);
  wchar_t *sid = nullptr;
  if (!known || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid, &sid))
    return false;
  const auto rule = QStringLiteral("D:P(A;OICI;FA;;;%1)(A;OICI;FA;;;SY)").arg(QString::fromWCharArray(sid));
  LocalFree(sid);
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(reinterpret_cast<LPCWSTR>(rule.utf16()), SDDL_REVISION_1,
                                                            &descriptor, nullptr))
    return false;
  BOOL present = FALSE, defaulted = FALSE;
  PACL list = nullptr;
  auto native = QDir::toNativeSeparators(path).toStdWString();
  const bool applied =
      GetSecurityDescriptorDacl(descriptor, &present, &list, &defaulted) && present &&
      SetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT,
                            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, list,
                            nullptr) == ERROR_SUCCESS;
  LocalFree(descriptor);
  return applied;
}
#else
bool restrictFolder(const QString &path)
{
  return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
}
#endif

std::optional<QSslConfiguration> usable(const QByteArray &pem, const QHostAddress &address)
{
  const QSslCertificate certificate(pem);
  const QSslKey key(pem, QSsl::Ec);
  if (certificate.isNull() || key.isNull() ||
      !certificate.subjectAlternativeNames().values(QSsl::IpAddressEntry).contains(address.toString()) ||
      certificate.effectiveDate() > QDateTime::currentDateTimeUtc() ||
      certificate.expiryDate() < QDateTime::currentDateTimeUtc().addDays(renewDays))
    return {};
  auto configuration = QSslConfiguration::defaultConfiguration();
  configuration.setProtocol(QSsl::TlsV1_2OrLater);
  configuration.setPeerVerifyMode(QSslSocket::VerifyNone); // Phones have no certificate of their own.
  configuration.setLocalCertificate(certificate);
  configuration.setPrivateKey(key);
  return configuration;
}
} // namespace

QString identityPath(const QString &folder)
{
  return QDir(folder).filePath("identity.pem");
}

std::optional<QSslConfiguration> serverIdentity(const QString &folder, const QHostAddress &address)
{
  if ((QSslSocket::activeBackend() != "openssl" && !QSslSocket::setActiveBackend("openssl")) ||
      !QSslSocket::supportsSsl())
    return {};
  if (!QDir().mkpath(folder) || !restrictFolder(folder))
    return {};
  constexpr auto ownerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
  QFile stored(identityPath(folder));
  if (stored.exists() && stored.setPermissions(ownerOnly) && stored.open(QIODevice::ReadOnly) &&
      stored.size() < 64 * 1024)
    if (const auto configuration = usable(stored.readAll(), address))
      return configuration;
  stored.close();

  auto pem = createIdentity(address);
  const auto configuration = usable(pem, address);
  QSaveFile file(identityPath(folder));
  const bool saved = configuration && file.open(QIODevice::WriteOnly) && file.setPermissions(ownerOnly) &&
                     file.write(pem) == pem.size() && file.commit();
  pem.fill('\0');
  return saved ? configuration : std::nullopt;
}
} // namespace deskskim::phone
