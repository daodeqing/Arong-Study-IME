#pragma once

#include <QFileSystemWatcher>
#include <QHash>
#include <QJsonValue>
#include <QLocale>
#include <QReadWriteLock>
#include <QTimer>
#include <QTranslator>

// Follows the language picked under Omarchy's Setup > Region > Language.
// Catalogs are flat JSON objects from English source text to translation, one
// per Omarchy language code (i18n/zh-CN.json, i18n/zh-TW.json), so QML keeps
// plain qsTr() and C++ keeps tr().
class AppTranslator : public QTranslator {
    Q_OBJECT
    Q_PROPERTY(QString language READ language NOTIFY changed)

public:
    explicit AppTranslator(const QString &languageFile = {}, const QString &catalogDirectory = ":/i18n",
                           QObject *parent = nullptr);
    ~AppTranslator() override;

    QString language() const;
    bool isEmpty() const override;
    QString translate(const char *context, const char *sourceText, const char *disambiguation = nullptr,
                      int n = -1) const override;

    static QString readLanguage(const QString &path);
    static QString pluralCategory(const QString &language, long long count);
    static QLocale formatLocale(const QString &language);

signals:
    void changed();

private:
    void reload();

    QString m_languageFile;
    QString m_catalogDirectory;
    struct Entry {
        QJsonValue value;
        QString language;
    };

    mutable QReadWriteLock m_lock;
    QString m_language;
    QHash<QString, Entry> m_strings;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
};
