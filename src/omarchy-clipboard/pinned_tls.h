// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <openssl/ssl.h>
#include <stdbool.h>

struct synNetContext;

SSL *deskskim_pinned_input(int fd, const char *pem, const char *pin);
bool deskskim_extension_open(struct synNetContext *context);
void deskskim_extension_close(struct synNetContext *context);
