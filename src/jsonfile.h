#pragma once

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

// Replaces the file as a whole or not at all; why not is the file's errorString().
inline bool saveJson(QSaveFile &file, const QJsonObject &contents) {
    QDir().mkpath(QFileInfo(file.fileName()).path());
    file.setDirectWriteFallback(false);
    return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(contents).toJson()) >= 0 && file.commit();
}
