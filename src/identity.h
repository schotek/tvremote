#pragma once

#include <QByteArray>
#include <QSslCertificate>
#include <QSslKey>
#include <QString>

// The certificate and key this computer shows an Android TV. The TV remembers
// the certificate when pairing, and lets only that certificate connect after.
struct Identity {
    QSslCertificate certificate;
    QSslKey key;

    bool isValid() const { return !certificate.isNull() && !key.isNull(); }
};

namespace identity {

// A new self-signed RSA certificate. Slow (it makes a 2048-bit key), so it
// happens once and the result is kept on disk.
Identity generate(const QString &commonName);

// The identity kept in the directory as cert.pem and key.pem, made on first
// use. An invalid Identity, and a reason, when it can't be read or written.
Identity load(const QString &directory, QString *error = nullptr);

// The modulus and public exponent of a certificate's RSA key, big-endian
// without leading zeros. False when the key isn't RSA.
bool rsaPublicNumbers(const QSslCertificate &certificate, QByteArray *modulus, QByteArray *exponent);

// Whether the text is a pairing code as the TV shows it: six hex digits.
bool isPairingCode(const QString &code);

// The secret that proves the code on the TV's screen was read: a SHA-256 over
// both public keys and the code's last four digits. Its first byte must equal
// the code's first two digits, which catches a mistyped code before the TV
// sees it; empty when it doesn't, or when either key isn't RSA.
QByteArray pairingSecret(const QSslCertificate &client, const QSslCertificate &server, const QString &code);

} // namespace identity
