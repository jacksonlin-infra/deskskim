// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "pinned_tls.h"
#include "net.h"
#include "os.h"

#include <openssl/crypto.h>
#include <openssl/x509.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

static bool hex_pin(const char *pin, char hex[static 65])
{
    if (!pin || strncmp(pin, "SHA256:", 7))
        return false;
    size_t used = 0;
    for (const char *p = pin + 7; *p; ++p) {
        if (*p == ':')
            continue;
        if (used == 64 || !strchr("0123456789abcdefABCDEF", *p))
            return false;
        hex[used++] = *p;
    }
    hex[used] = '\0';
    return used == 64;
}

SSL *deskskim_pinned_input(int fd, const char *pem, const char *pin)
{
    char hex[65];
    unsigned char expected[32], digest[EVP_MAX_MD_SIZE];
    size_t expected_len = 0;
    unsigned int length = 0;
    if (!hex_pin(pin, hex) || !OPENSSL_hexstr2buf_ex(expected, sizeof(expected), &expected_len, hex, ':') ||
        expected_len != sizeof(expected))
        return NULL;

    SSL_CTX *tls = SSL_CTX_new(TLS_client_method());
    if (!tls)
        return NULL;
    const bool ready = SSL_CTX_set_min_proto_version(tls, TLS1_2_VERSION) &&
                       SSL_CTX_use_certificate_chain_file(tls, pem) == 1 &&
                       SSL_CTX_use_PrivateKey_file(tls, pem, SSL_FILETYPE_PEM) == 1 &&
                       SSL_CTX_check_private_key(tls) == 1;
    SSL *session = ready ? SSL_new(tls) : NULL;
    SSL_CTX_free(tls);
    if (!session)
        return NULL;

    // The paired self-signed certificate is checked before exchanging input messages.
    if (SSL_set_fd(session, fd) != 1 || SSL_connect(session) != 1) {
        SSL_free(session);
        return NULL;
    }
    X509 *cert = SSL_get1_peer_certificate(session);
    bool trusted = cert && X509_digest(cert, EVP_sha256(), digest, &length) == 1 && length == expected_len &&
                   CRYPTO_memcmp(expected, digest, length) == 0 &&
                   X509_cmp_current_time(X509_get0_notBefore(cert)) < 0 && X509_cmp_current_time(X509_get0_notAfter(cert)) > 0;
    X509_free(cert);
    if (!trusted) {
        SSL_free(session);
        return NULL;
    }
    return session;
}

bool deskskim_extension_open(struct synNetContext *context)
{
    fprintf(stderr, "DeskSkim event: connected\n");
    if (context->extension_fd >= 0)
        return true;

    static const char name[] = "deskskim-omarchy-extension";
    static const char label[] = "EXPORTER-DeskSkim-input-association-v1";
    char executable[PATH_MAX], hex[65];
    unsigned char token[32];
    ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (length <= 0 || !hex_pin(context->tls_hash, hex))
        return false;
    executable[length] = '\0';
    char *directory = strrchr(executable, '/');
    if (!directory || sizeof(executable) - (size_t)(directory + 1 - executable) < sizeof(name))
        return false;
    memcpy(directory + 1, name, sizeof(name));
    if (SSL_export_keying_material(context->tls_ctx, token, sizeof(token), label, sizeof(label) - 1, NULL, 0, 0) != 1)
        return false;

    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) {
        OPENSSL_cleanse(token, sizeof(token));
        return false;
    }
    char *pem = osGetHomeConfigPath("tls/cert");
    const pid_t child = fork();
    if (child == 0) {
        close(pair[0]);
        if (pair[1] != STDIN_FILENO) {
            if (dup2(pair[1], STDIN_FILENO) == -1)
                _exit(2);
            close(pair[1]);
        } else {
            fcntl(STDIN_FILENO, F_SETFD, 0);
        }
        execl(executable, name, context->host, context->port, pem, hex, (char *)NULL);
        _exit(2);
    }
    free(pem);
    close(pair[1]);
    const bool sent = child > 0 && send(pair[0], token, sizeof(token), MSG_NOSIGNAL) == sizeof(token);
    OPENSSL_cleanse(token, sizeof(token));
    if (!sent) {
        close(pair[0]);
        return false;
    }
    context->extension_fd = pair[0];
    return true;
}

void deskskim_extension_close(struct synNetContext *context)
{
    if (context->extension_started) fprintf(stderr, "DeskSkim event: disconnected\n");
    if (context->extension_fd >= 0) {
        close(context->extension_fd);
        context->extension_fd = -1;
    }
}
