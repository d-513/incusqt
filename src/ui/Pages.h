// The sections of the application, each built on ResourcePage.
#pragma once

#include "ResourcePage.h"

#include <QJsonObject>
#include <QString>
#include <functional>

class QDialog;

struct Nav {
    // Open the detail view of an instance, optionally on a specific tab
    // ("overview", "terminal", "console", ...).
    std::function<void(const QString &instance, const QString &tab)> openInstance;
};

namespace Pages {
ResourcePage *instances(Nav nav);
ResourcePage *profiles();
ResourcePage *networks();
ResourcePage *networkAcls();
ResourcePage *networkZones();
ResourcePage *storagePools();
ResourcePage *volumes();
ResourcePage *buckets();
ResourcePage *images();
ResourcePage *projects();
ResourcePage *operations();
ResourcePage *warnings();
ResourcePage *certificates();
ResourcePage *clusterMembers();
QWidget *server();

// Shared helpers
QString S(const QJsonObject &o, const char *key);
QString describe(const Rows &rows);                         // "a, b and 2 more"
bool confirmDelete(QWidget *parent, const QString &noun, const Rows &rows);
QDialog *listDialog(QWidget *parent, const QString &title, ResourcePage *page);
QString instanceAddresses(const QJsonObject &instance, const QString &family);
void instanceAction(const QString &name, const QString &action, bool force = false);
void deleteInstance(const QString &name, bool running, QObject *ctx = nullptr, std::function<void()> done = {});
}

// CreateInstance.cpp
void showCreateInstance(QWidget *parent, const QJsonObject &localImage = {});
void showRemoteImages(QWidget *parent, std::function<void(const QJsonObject &image)> picked,
                      const QString &action);
