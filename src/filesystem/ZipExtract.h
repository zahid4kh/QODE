#pragma once

#include <QString>

#include <functional>

// Unpacks a .zip (stored and deflated entries, no zip64, no encryption) with zlib, the same on every OS: GNU tar cannot
// read zips, and `unzip` is not always installed. Unix permission bits recorded in the archive are applied, so scripts
// such as the Android command-line tools' bin/sdkmanager stay executable. Entries that would land outside `dir`
// (absolute names, "..") and symbolic links are refused. Blocking: call it from a worker thread for big archives.
namespace ZipExtract {

// `progress(done, total)` gets the compressed bytes read so far; returning false from it cancels (error "Cancelled").
bool extract(const QString &zip, const QString &dir, QString *error, const std::function<bool(qint64, qint64)> &progress = {});

} // namespace ZipExtract
