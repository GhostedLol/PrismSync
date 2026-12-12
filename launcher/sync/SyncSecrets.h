// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QString>

// Stores the cloud password (a Koofr app password) outside the settings file:
// Windows Credential Manager, the Secret Service / KWallet on Linux (via QtKeychain),
// or, when neither is available, a private file in the data folder.
namespace SyncSecrets {
bool store(const QString& account, const QString& secret, QString* error = nullptr);
QString load(const QString& account, bool* found = nullptr);
void remove(const QString& account);
// Where secrets go on this system, for the settings page.
QString storageDescription();
bool isEncrypted();
}  // namespace SyncSecrets
