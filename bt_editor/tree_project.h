#pragma once

#include <QDomDocument>
#include <QMap>
#include <QStringList>

class TreeProject
{
public:
    static TreeProject open(const QString& path);

    QDomDocument combinedDocument() const;
    QString entryPath() const { return _entry; }
    QStringList files() const { return _paths; }
    QMap<QString, QString> treeFiles() const { return _tree_files; }
    bool isMultiFile() const;

    void captureBaseline(const QDomDocument& editor_document);
    void renameTree(const QString& old_name, const QString& new_name);
    void moveTree(const QString& tree, const QString& path);
    void save(const QDomDocument& editor_document);

private:
    struct Source
    {
        QDomDocument document;
        QByteArray bytes;
    };

    void readFile(const QString& path, QStringList& active);
    QString _entry;
    QStringList _paths;
    QMap<QString, Source> _sources;
    QMap<QString, QString> _tree_files;
    QMap<QString, QString> _model_files;
    QDomDocument _baseline;
};
