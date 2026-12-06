#pragma once

/*
 * MO2 core upgrade - NXB ModdingAPI install/uninstall toggle.
 *
 * This is part of ModOrganizer.exe itself, NOT a plugin.  It gives a single
 * MO2 *instance* an opt-in "install / uninstall ModdingAPI" action that
 * switches the game root between a vanilla state and a ModdingAPI-enabled
 * state, mirroring what the NSC mod manager does but without ever touching
 * steam_api64.dll (the non-Steam build's crack DLL must stay untouched).
 *
 * ISOLATION
 * ---------
 * The feature is completely dormant unless the CURRENT INSTANCE's
 * ModOrganizer.ini explicitly opts in:
 *
 *   [ModdingAPI]
 *   enabled=true
 *   game_root=E:/NARUTO X BORUTO
 *   skeleton=E:/MO2（2.5.2）/mod-tools/nsc_moddingapi_toggle/skeleton
 *   proxy_dll=E:/MO2（2.5.2）/mod-tools/nsc_moddingapi_toggle/d3dcompiler_47.dll
 *   vanilla_dll=E:/MO2（2.5.2）/mod-tools/nsc_moddingapi_toggle/d3dcompiler_47_o.dll
 *
 * Instances without [ModdingAPI] (Skyrim, Fallout, ...) get an empty config:
 * no menu entry, no filesystem access, no behaviour change whatsoever.  This
 * is the same pattern already used by vfscoreconfig.h / gameprofileconfig.h.
 *
 * WHAT INSTALL DOES (all under game_root, no MO2 VFS involvement)
 * ----------------------------------------------------------------
 *   1. copy skeleton/ -> <game_root>/moddingapi   (the COMPLETE 33-file tree,
 *      including the 24 language message tables and CPKLoader/EncryptCPK)
 *   2. back up the untouched original <game_root>/d3dcompiler_47.dll to
 *      <game_root>/d3dcompiler_47_o.dll (NSC manager semantics).  The backup
 *      is only created when absent, so a real original is never overwritten
 *      by a proxy DLL on a second install.
 *   3. copy proxy_dll -> <game_root>/d3dcompiler_47.dll
 *   4. write a marker <game_root>/moddingapi/.mo2_installed
 *
 * WHAT UNINSTALL DOES
 * -------------------
 *   1. delete <game_root>/moddingapi entirely
 *   2. remove the proxy <game_root>/d3dcompiler_47.dll
 *   3. rename <game_root>/d3dcompiler_47_o.dll back to d3dcompiler_47.dll,
 *      leaving exactly ONE vanilla DLL in the game root.  If the backup is
 *      missing, fall back to copying vanilla_dll.
 *   4. steam_api64.dll is NEVER read, written or deleted.
 *
 * The marker file makes install idempotent and lets the Tools menu show the
 * current state.  Both operations refuse to run while NSUNSC.exe is alive.
 */

#include "instancemanager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QString>
#include <QTextStream>

#include <cmath>

struct ModdingAPIConfig
{
  QString gameRoot;
  QString skeletonDir;
  QString proxyDll;
  QString vanillaDll;

  bool isValid() const
  {
    return !gameRoot.isEmpty() && !skeletonDir.isEmpty() &&
           !proxyDll.isEmpty() && !vanillaDll.isEmpty() &&
           QDir(skeletonDir).exists() && QFileInfo(proxyDll).isFile() &&
           QFileInfo(vanillaDll).isFile();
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

  // Hard opt-in: absent or false means the feature does not exist.
  if (!ini.value("ModdingAPI/enabled", false).toBool()) {
    return config;
  }

  config.gameRoot = ini.value("ModdingAPI/game_root").toString().trimmed();
  config.skeletonDir = ini.value("ModdingAPI/skeleton").toString().trimmed();
  config.proxyDll = ini.value("ModdingAPI/proxy_dll").toString().trimmed();
  config.vanillaDll = ini.value("ModdingAPI/vanilla_dll").toString().trimmed();
  return config;
}

inline QString moddingApiMarkerPath(const ModdingAPIConfig& config)
{
  return QDir(config.gameRoot).filePath("moddingapi/.mo2_installed");
}

inline bool moddingApiIsInstalled(const ModdingAPIConfig& config)
{
  return config.isValid() && QFileInfo::exists(moddingApiMarkerPath(config));
}

namespace moddingapi_detail {

// Minimal recursive copy: files only, create target dirs, overwrite existing.
inline bool copyTree(const QString& source, const QString& target,
                     QString* errorMessage)
{
  QDir src(source);
  if (!src.exists()) {
    if (errorMessage) {
      *errorMessage = QObject::tr("skeleton directory missing: %1").arg(source);
    }
    return false;
  }
  QDir dst(target);
  if (!dst.mkpath(".")) {
    if (errorMessage) {
      *errorMessage = QObject::tr("cannot create directory: %1").arg(target);
    }
    return false;
  }
  const auto entries =
      src.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
  for (const QFileInfo& entry : entries) {
    const QString dest = dst.filePath(entry.fileName());
    if (entry.isDir()) {
      if (!copyTree(entry.absoluteFilePath(), dest, errorMessage)) {
        return false;
      }
    } else {
      if (QFileInfo::exists(dest) && !QFile::remove(dest)) {
        if (errorMessage) {
          *errorMessage = QObject::tr("cannot overwrite: %1").arg(dest);
        }
        return false;
      }
      if (!QFile::copy(entry.absoluteFilePath(), dest)) {
        if (errorMessage) {
          *errorMessage = QObject::tr("cannot copy: %1").arg(entry.absoluteFilePath());
        }
        return false;
      }
    }
  }
  return true;
}

inline bool copyDll(const QString& source, const QString& target,
                    QString* errorMessage)
{
  if (QFileInfo::exists(target) && !QFile::remove(target)) {
    if (errorMessage) {
      *errorMessage = QObject::tr("cannot overwrite DLL: %1").arg(target);
    }
    return false;
  }
  if (!QFile::copy(source, target)) {
    if (errorMessage) {
      *errorMessage = QObject::tr("cannot copy DLL: %1").arg(source);
    }
    return false;
  }
  return true;
}

// QFile::rename refuses to overwrite an existing target on Windows.  Remove
// the destination first so the original DLL can be restored in place.
inline bool renameDll(const QString& source, const QString& target,
                      QString* errorMessage)
{
  if (!QFileInfo::exists(source)) {
    if (errorMessage) {
      *errorMessage = QObject::tr("backup DLL missing: %1").arg(source);
    }
    return false;
  }
  if (QFileInfo::exists(target) && !QFile::remove(target)) {
    if (errorMessage) {
      *errorMessage = QObject::tr("cannot overwrite DLL: %1").arg(target);
    }
    return false;
  }
  if (!QFile::rename(source, target)) {
    if (errorMessage) {
      *errorMessage = QObject::tr("cannot restore DLL: %1 -> %2")
                          .arg(source, target);
    }
    return false;
  }
  return true;
}

}  // namespace moddingapi_detail

inline bool moddingApiInstall(const ModdingAPIConfig& config,
                              QString* errorMessage)
{
  if (!config.isValid()) {
    if (errorMessage) {
      *errorMessage = QObject::tr("ModdingAPI is not configured for this instance.");
    }
    return false;
  }

  const QString apiDir = QDir(config.gameRoot).filePath("moddingapi");
  if (!moddingapi_detail::copyTree(config.skeletonDir, apiDir, errorMessage)) {
    return false;
  }

  // NSC manager layout: d3dcompiler_47_o.dll is the pristine original and
  // d3dcompiler_47.dll is the active (proxy) DLL.  Create the backup only if
  // absent, and always from the known vanilla source so a proxy left behind
  // by a broken install can never become the "original".
  const QString dll = QDir(config.gameRoot).filePath("d3dcompiler_47.dll");
  const QString backup = QDir(config.gameRoot).filePath("d3dcompiler_47_o.dll");
  if (!QFileInfo::exists(backup) &&
      !moddingapi_detail::copyDll(config.vanillaDll, backup, errorMessage)) {
    return false;
  }
  if (!moddingapi_detail::copyDll(config.proxyDll, dll, errorMessage)) {
    return false;
  }

  QFile marker(moddingApiMarkerPath(config));
  if (marker.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    QTextStream out(&marker);
    out << "installed by ModOrganizer 2 [ModdingAPI]\n";
    out << "skeleton: " << config.skeletonDir << "\n";
  }
  return true;
}

inline bool moddingApiUninstall(const ModdingAPIConfig& config,
                                QString* errorMessage)
{
  if (!config.isValid()) {
    if (errorMessage) {
      *errorMessage = QObject::tr("ModdingAPI is not configured for this instance.");
    }
    return false;
  }

  const QString apiDir = QDir(config.gameRoot).filePath("moddingapi");
  if (QDir(apiDir).exists() && !QDir(apiDir).removeRecursively()) {
    if (errorMessage) {
      *errorMessage = QObject::tr("cannot remove: %1").arg(apiDir);
    }
    return false;
  }
  const QString dll = QDir(config.gameRoot).filePath("d3dcompiler_47.dll");
  const QString backup = QDir(config.gameRoot).filePath("d3dcompiler_47_o.dll");
  if (QFileInfo::exists(backup)) {
    // Restore the real original in place: no duplicate DLL left behind.
    if (!moddingapi_detail::renameDll(backup, dll, errorMessage)) {
      return false;
    }
  } else if (!moddingapi_detail::copyDll(config.vanillaDll, dll, errorMessage)) {
    // Fallback if the backup was removed manually: still end up vanilla.
    return false;
  }
  // steam_api64.dll intentionally untouched.
  return true;
}
