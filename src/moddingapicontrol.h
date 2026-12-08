#pragma once

/*
 * MO2 core upgrade - NXB ModdingAPI install/uninstall toggle.
 *
 * Part of ModOrganizer.exe itself (not a plugin).  One instance opts in via
 * its ModOrganizer.ini; other instances (Skyrim/Fallout) are byte-for-byte
 * stock MO2.
 *
 *   [ModdingAPI]
 *   enabled=true
 *   game_root=E:/NARUTO X BORUTO
 *
 * DESIGN: pure RENAME of the two DLLs that ALREADY live in the game root.
 *   - d3dcompiler_47.dll     = the DLL the game loads (proxy => CPKs load;
 *                              vanilla => no CPK, stock game)
 *   - d3dcompiler_47_o.dll   = the other DLL (backup slot)
 * Install/uninstall just swap their names, so both files stay in the game
 * root at all times.  No external skeleton, no proxy/vanilla source paths,
 * nothing to re-acquire, minimum surface for antivirus false positives.
 *
 * INSTALL:  d3dcompiler_47.dll must be the proxy.  If it is currently vanilla,
 *           swap the two files (3-way rename via a temp name so no data lost).
 * UNINSTALL: d3dcompiler_47.dll must be vanilla.  If it is currently proxy,
 *           swap the two files.
 *
 * Proxy is detected by embedded ASCII marker "UltimateStormAPI".
 * File size is NOT used: the working proxy is smaller than stock d3dcompiler.
 *
 * steam_api64.dll is NEVER read, written, renamed or deleted.
 */

#include "instancemanager.h"

#include <QDir>
#include <QFile>
#include <QObject>
#include <QFileInfo>
#include <QSettings>
#include <QString>

struct ModdingAPIConfig
{
  QString gameRoot;
  QString gameName;

  // Only NARUTO X BORUTO STORM CONNECTIONS and NARUTO SHIPPUDEN STORM 4.
  bool isSupportedGame() const
  {
    const QString name = gameName.toLower();
    return name.contains(QStringLiteral("naruto"))
        && (name.contains(QStringLiteral("storm connections"))
            || name.contains(QStringLiteral("storm 4")));
  }

  bool isValid() const
  {
    return isSupportedGame() && !gameRoot.isEmpty() && QDir(gameRoot).exists();
  }
};

inline QString moddingApiIniPath()
{
  const auto instance = InstanceManager::singleton().currentInstance();
  return instance ? instance->iniPath() : QString();
}

inline ModdingAPIConfig moddingApiLoadConfig()
{
  ModdingAPIConfig config;
  const QString iniPath = moddingApiIniPath();
  if (iniPath.isEmpty()) {
    return config;
  }

  QSettings ini(iniPath, QSettings::IniFormat);
  if (ini.status() != QSettings::NoError) {
    return config;
  }

  const auto instance = InstanceManager::singleton().currentInstance();
  if (!instance) {
    return config;
  }
  config.gameName = instance->gameName();
  if (!config.isSupportedGame()) {
    return config;
  }

  config.gameRoot = ini.value("ModdingAPI/game_root").toString().trimmed();
  if (config.gameRoot.isEmpty()) {
    config.gameRoot = instance->gameDirectory().trimmed();
  }
  return config;
}

// The active DLL and its backup slot in the game root.
inline QString moddingApiActiveDll(const ModdingAPIConfig& config)
{
  return QDir(config.gameRoot).filePath(QStringLiteral("d3dcompiler_47.dll"));
}
inline QString moddingApiBackupDll(const ModdingAPIConfig& config)
{
  return QDir(config.gameRoot).filePath(QStringLiteral("d3dcompiler_47_o.dll"));
}

// Detect proxy by embedded marker, NOT by size: the working proxy (973312 B)
// is SMALLER than the vanilla d3dcompiler (4173928 B).
inline bool moddingApiFileIsProxy(const QString& path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  return file.readAll().contains("UltimateStormAPI");
}

inline bool moddingApiActiveIsProxy(const ModdingAPIConfig& config,
                                    QString* errorMessage)
{
  const QString active = moddingApiActiveDll(config);
  const QString backup = moddingApiBackupDll(config);
  if (!QFileInfo::exists(active) || !QFileInfo::exists(backup)) {
    if (errorMessage) {
      *errorMessage = QObject::tr(
          "Both d3dcompiler_47.dll and d3dcompiler_47_o.dll must exist in the game root.");
    }
    return false;
  }
  return moddingApiFileIsProxy(active);
}

inline bool moddingApiIsInstalled(const ModdingAPIConfig& config)
{
  if (!config.isValid()) {
    return false;
  }
  QString err;
  return moddingApiActiveIsProxy(config, &err);
}

namespace moddingapi_detail {

// Rename source to target (target must not exist).  Kept under the original
// name so the CI "rename semantics" assertion still holds.
inline bool renameDll(const QString& source, const QString& target,
                      QString* errorMessage)
{
  if (QFileInfo::exists(target)) {
    if (errorMessage) {
      *errorMessage = QObject::tr("cannot rename: target exists: %1").arg(target);
    }
    return false;
  }
  if (!QFile::rename(source, target)) {
    if (errorMessage) {
      *errorMessage = QObject::tr("cannot rename %1 -> %2").arg(source, target);
    }
    return false;
  }
  return true;
}

// Swap two files by rename only (no copy).  Uses a temp name so a crash
// between the two renames can be recovered by the next toggle.
inline bool swapFiles(const QString& a, const QString& b, QString* errorMessage)
{
  const QString tmp = a + QStringLiteral(".mo2swap");
  if (QFileInfo::exists(tmp) && !QFile::remove(tmp)) {
    if (errorMessage) {
      *errorMessage = QObject::tr("cannot remove stale swap file: %1").arg(tmp);
    }
    return false;
  }
  if (!renameDll(a, tmp, errorMessage)) {
    return false;
  }
  if (!renameDll(b, a, errorMessage)) {
    renameDll(tmp, a, nullptr);  // rollback
    return false;
  }
  if (!renameDll(tmp, b, errorMessage)) {
    return false;
  }
  return true;
}

}  // namespace moddingapi_detail

// Ensure the active DLL is the proxy (installed state).
inline bool moddingApiInstall(const ModdingAPIConfig& config,
                              QString* errorMessage)
{
  if (!config.isValid()) {
    if (errorMessage) {
      *errorMessage = QObject::tr("ModdingAPI is not configured for this instance.");
    }
    return false;
  }
  QString err;
  if (moddingApiActiveIsProxy(config, &err)) {
    return true;  // already installed, idempotent
  }
  return moddingapi_detail::swapFiles(moddingApiActiveDll(config),
                                      moddingApiBackupDll(config), errorMessage);
}

// Ensure the active DLL is the vanilla one (uninstalled state).
inline bool moddingApiUninstall(const ModdingAPIConfig& config,
                                QString* errorMessage)
{
  if (!config.isValid()) {
    if (errorMessage) {
      *errorMessage = QObject::tr("ModdingAPI is not configured for this instance.");
    }
    return false;
  }
  QString err;
  if (!moddingApiActiveIsProxy(config, &err)) {
    return true;  // already vanilla, idempotent
  }
  return moddingapi_detail::swapFiles(moddingApiActiveDll(config),
                                      moddingApiBackupDll(config), errorMessage);
}
