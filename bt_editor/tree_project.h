#pragma once

#include <QDomDocument>
#include <QMap>
#include <QStringList>
#include <optional>

#include "bt_editor_base.h"

class TreeProject {
 public:
  struct SaveSnapshot {
    QDomDocument document;
    QStringList incomplete_trees;
    const NodeModels& models;
    bool validate_ports = true;
  };

  static TreeProject open(const QString& path);
  static void validateDocument(const SaveSnapshot& snapshot);

  QDomDocument combinedDocument() const;
  QString entryPath() const { return _entry; }
  QStringList files() const { return _paths; }
  QMap<QString, QString> treeFiles() const { return _tree_files; }
  bool isMultiFile() const;
  QStringList includes(const QString& path) const;
  TreeProject saveIncludes(const QString& path, const QStringList& includes,
                           const NodeModels& known_models) const;

  void captureBaseline(const QDomDocument& editor_document);
  bool hasChanges(const QDomDocument& editor_document) const;
  void renameTree(const QString& old_name, const QString& new_name);
  void moveTree(const QString& tree, const QString& path);
  // An active tree selects its owning file. Otherwise save the whole project.
  QString save(const SaveSnapshot& snapshot,
               const std::optional<QString>& active_tree = std::nullopt);

 private:
  struct Source {
    QDomDocument document;
    QByteArray bytes;
  };

  void readFile(const QString& path, QStringList& active,
                const QString& edited_path = {},
                const QDomDocument& edited_file = {});
  TreeProject withFile(const QString& path, const QDomDocument& file) const;
  void validateHierarchy() const;
  void validateSave(const SaveSnapshot& snapshot, const QString& file) const;
  QString _entry;
  QStringList _paths;
  QMap<QString, Source> _sources;
  QMap<QString, QString> _tree_files;
  QMap<QString, QString> _move_origins;
  QMap<QString, QString> _model_files;
  QDomDocument _baseline;
};
