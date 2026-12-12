#include "identity.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSaveFile>

#include <memory>

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

namespace identity {

namespace {

template <typename T, void (*release)(T *)>
struct Releaser {
    void operator()(T *value) const { release(value); }
};
using Key = std::unique_ptr<EVP_PKEY, Releaser<EVP_PKEY, EVP_PKEY_free>>;
using Certificate = std::unique_ptr<X509, Releaser<X509, X509_free>>;
using Number = std::unique_ptr<BIGNUM, Releaser<BIGNUM, BN_free>>;
using Name = std::unique_ptr<X509_NAME, Releaser<X509_NAME, X509_NAME_free>>;

struct BioReleaser {
    void operator()(BIO *bio) const { BIO_free(bio); }
};
using Memory = std::unique_ptr<BIO, BioReleaser>;

QByteArray contents(BIO *bio) {
    char *data = nullptr;
    const long size = BIO_get_mem_data(bio, &data);
    return size > 0 ? QByteArray(data, static_cast<qsizetype>(size)) : QByteArray();
}

QByteArray bytes(const BIGNUM *number) {
    QByteArray out(BN_num_bytes(number), Qt::Uninitialized);
    BN_bn2bin(number, reinterpret_cast<unsigned char *>(out.data()));
    return out;
}

bool fail(QString *error, const QString &reason) {
    if (error)
        *error = reason;
    return false;
}

bool writeFile(const QString &path, const QByteArray &data, bool secret, QString *error) {
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly))
        return fail(error, file.errorString());
    // The private key is for this user alone.
    if (secret)
        file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    if (file.write(data) != data.size() || !file.commit())
        return fail(error, file.errorString());
    return true;
}

} // namespace

Identity generate(const QString &commonName) {
    Key key(EVP_RSA_gen(2048));
    Certificate certificate(X509_new());
    if (!key || !certificate)
        return Identity();

    X509_set_version(certificate.get(), 2);
    ASN1_INTEGER_set(X509_get_serialNumber(certificate.get()), 1000);
    X509_gmtime_adj(X509_getm_notBefore(certificate.get()), 0);
    X509_gmtime_adj(X509_getm_notAfter(certificate.get()), 60L * 60 * 24 * 365 * 10);
    X509_set_pubkey(certificate.get(), key.get());

    const QByteArray name = commonName.toUtf8();
    // Self-signed: the subject and the issuer are the same name.
    Name subject(X509_NAME_new());
    X509_NAME_add_entry_by_txt(subject.get(), "CN", MBSTRING_UTF8,
                               reinterpret_cast<const unsigned char *>(name.constData()), static_cast<int>(name.size()),
                               -1, 0);
    X509_set_subject_name(certificate.get(), subject.get());
    X509_set_issuer_name(certificate.get(), subject.get());
    if (!X509_sign(certificate.get(), key.get(), EVP_sha256()))
        return Identity();

    Memory certificatePem(BIO_new(BIO_s_mem())), keyPem(BIO_new(BIO_s_mem()));
    if (!PEM_write_bio_X509(certificatePem.get(), certificate.get())
        || !PEM_write_bio_PrivateKey(keyPem.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr))
        return Identity();

    Identity made;
    made.certificate = QSslCertificate(contents(certificatePem.get()), QSsl::Pem);
    made.key = QSslKey(contents(keyPem.get()), QSsl::Rsa, QSsl::Pem);
    return made;
}

Identity load(const QString &directory, QString *error) {
    const QString certificatePath = directory + "/cert.pem", keyPath = directory + "/key.pem";
    QFile certificateFile(certificatePath), keyFile(keyPath);
    if (certificateFile.open(QIODevice::ReadOnly) && keyFile.open(QIODevice::ReadOnly)) {
        Identity kept;
        kept.certificate = QSslCertificate(certificateFile.readAll(), QSsl::Pem);
        kept.key = QSslKey(keyFile.readAll(), QSsl::Rsa, QSsl::Pem);
        if (kept.isValid())
            return kept;
        // An identity that can't be read is not replaced: every TV paired
        // with it would have to be paired again.
        fail(error, "The certificate in " + directory + " can't be read");
        return Identity();
    }

    Identity made = generate("tvremote");
    if (!made.isValid()) {
        fail(error, "The certificate couldn't be made");
        return Identity();
    }
    if (!QDir().mkpath(directory)) {
        fail(error, "Can't create " + directory);
        return Identity();
    }
    if (!writeFile(keyPath, made.key.toPem(), true, error) || !writeFile(certificatePath, made.certificate.toPem(), false, error))
        return Identity();
    return made;
}

bool rsaPublicNumbers(const QSslCertificate &certificate, QByteArray *modulus, QByteArray *exponent) {
    const QByteArray der = certificate.toDer();
    const unsigned char *data = reinterpret_cast<const unsigned char *>(der.constData());
    Certificate parsed(d2i_X509(nullptr, &data, static_cast<long>(der.size())));
    if (!parsed)
        return false;
    EVP_PKEY *key = X509_get0_pubkey(parsed.get());
    if (!key || EVP_PKEY_get_base_id(key) != EVP_PKEY_RSA)
        return false;
    BIGNUM *n = nullptr, *e = nullptr;
    const bool read = EVP_PKEY_get_bn_param(key, OSSL_PKEY_PARAM_RSA_N, &n)
                      && EVP_PKEY_get_bn_param(key, OSSL_PKEY_PARAM_RSA_E, &e);
    Number modulusNumber(n), exponentNumber(e);
    if (!read)
        return false;
    *modulus = bytes(n);
    *exponent = bytes(e);
    return true;
}

bool isPairingCode(const QString &code) {
    if (code.size() != 6)
        return false;
    for (const QChar c : code)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    return true;
}

QByteArray pairingSecret(const QSslCertificate &client, const QSslCertificate &server, const QString &code) {
    QByteArray clientModulus, clientExponent, serverModulus, serverExponent;
    if (!isPairingCode(code) || !rsaPublicNumbers(client, &clientModulus, &clientExponent)
        || !rsaPublicNumbers(server, &serverModulus, &serverExponent))
        return {};

    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(clientModulus);
    hash.addData(clientExponent);
    hash.addData(serverModulus);
    hash.addData(serverExponent);
    hash.addData(QByteArray::fromHex(code.mid(2).toLatin1()));
    const QByteArray secret = hash.result();
    if (static_cast<quint8>(secret[0]) != code.left(2).toUInt(nullptr, 16))
        return {};
    return secret;
}

} // namespace identity
