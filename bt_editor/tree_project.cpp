#include "tree_project.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

namespace
{
[[noreturn]] void fail(const QString& message)
{
    throw std::runtime_error(message.toStdString());
}

QString canonicalPath(const QString& path)
{
    QFileInfo info(path);
    const auto canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}

QString treeName(const QDomElement& tree)
{
    return tree.attribute("ID", QStringLiteral("BehaviorTree"));
}

QDomElement childWithId(const QDomElement& parent, const QString& tag, const QString& id)
{
    for (auto item = parent.firstChildElement(tag); !item.isNull(); item = item.nextSiblingElement(tag))
    {
        if (item.attribute("ID", tag == "BehaviorTree" ? QStringLiteral("BehaviorTree") : QString()) == id)
        {
            return item;
        }
    }
    return {};
}

bool sameContent(const QDomElement& first, const QDomElement& second)
{
    QDomDocument a;
    QDomDocument b;
    a.appendChild(a.importNode(first, true));
    b.appendChild(b.importNode(second, true));
    return a.toByteArray() == b.toByteArray();
}

void copyExtraAttributes(QDomElement source, QDomElement target, const QStringList& controlled)
{
    const auto attrs = source.attributes();
    for (int i = 0; i < attrs.size(); ++i)
    {
        const auto attr = attrs.item(i).toAttr();
        if (!controlled.contains(attr.name()))
        {
            target.setAttribute(attr.name(), attr.value());
        }
    }
}
}  // namespace

TreeProject TreeProject::open(const QString& path)
{
    TreeProject project;
    project._entry = canonicalPath(path);
    QStringList active;
    project.readFile(project._entry, active);
    return project;
}

void TreeProject::readFile(const QString& path, QStringList& active)
{
    if (active.contains(path))
    {
        fail(QStringLiteral("Cyclic XML include: %1").arg((active + QStringList{path}).join(" → ")));
    }
    if (_sources.contains(path))
    {
        return;
    }
    if (active.size() >= 128)
    {
        fail(QStringLiteral("XML includes are nested more than 128 levels at %1.").arg(path));
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        fail(QStringLiteral("Could not read %1: %2").arg(path, file.errorString()));
    }
    Source source;
    source.bytes = file.readAll();
    QString error;
    int line = 0;
    if (!source.document.setContent(source.bytes, &error, &line))
    {
        fail(QStringLiteral("%1, line %2: %3").arg(path).arg(line).arg(error));
    }
    const auto root = source.document.documentElement();
    if (root.tagName() != "root")
    {
        fail(QStringLiteral("%1 must have a <root> element.").arg(path));
    }

    _paths.append(path);
    _sources.insert(path, source);
    for (auto tree = root.firstChildElement("BehaviorTree"); !tree.isNull(); tree = tree.nextSiblingElement("BehaviorTree"))
    {
        const auto name = treeName(tree);
        if (_tree_files.contains(name))
        {
            fail(QStringLiteral("BehaviorTree ID '%1' appears in %2 and %3.")
                     .arg(name, _tree_files.value(name), path));
        }
        _tree_files.insert(name, path);
    }
    auto models = root.firstChildElement("TreeNodesModel");
    for (auto model = models.firstChildElement(); !model.isNull(); model = model.nextSiblingElement())
    {
        const auto id = model.attribute("ID");
        if (!_model_files.contains(id))
        {
            _model_files.insert(id, path);
        }
    }

    active.append(path);
    const auto dir = QFileInfo(path).absoluteDir();
    for (auto include = root.firstChildElement("include"); !include.isNull(); include = include.nextSiblingElement("include"))
    {
        const auto relative = include.attribute("path");
        if (relative.isEmpty())
        {
            fail(QStringLiteral("An <include> in %1 has no path.").arg(path));
        }
        if (QDir::isRelativePath(relative) && include.hasAttribute("ros_pkg"))
        {
            const auto package = include.attribute("ros_pkg");
            QString resolved;
            const auto prefixes = qEnvironmentVariable("AMENT_PREFIX_PATH").split(QDir::listSeparator());
            for (const auto& prefix : prefixes)
            {
                if (!prefix.isEmpty() &&
                    QFileInfo::exists(QDir(prefix).filePath("share/ament_index/resource_index/packages/" + package)))
                {
                    resolved = QDir(prefix).filePath("share/" + package + '/' + relative);
                    break;
                }
            }
            if (resolved.isEmpty())
            {
                fail(QStringLiteral("ROS package '%1' in %2 is missing from AMENT_PREFIX_PATH.")
                         .arg(package, path));
            }
            readFile(canonicalPath(resolved), active);
        }
        else
        {
            readFile(canonicalPath(dir.absoluteFilePath(relative)), active);
        }
    }
    active.removeLast();
}

bool TreeProject::isMultiFile() const
{
    return _paths.size() > 1 || _entry.endsWith(".btproj", Qt::CaseInsensitive);
}

QDomDocument TreeProject::combinedDocument() const
{
    QDomDocument combined;
    const auto entry_root = _sources.value(_entry).document.documentElement();
    auto root = combined.importNode(entry_root, false).toElement();
    combined.appendChild(root);
    auto models = combined.createElement("TreeNodesModel");
    for (const auto& path : _paths)
    {
        const auto file_root = _sources.value(path).document.documentElement();
        const auto file_format = file_root.attribute("BTCPP_format");
        auto format = root.attribute("BTCPP_format");
        if (!format.isEmpty() && !file_format.isEmpty() && file_format != format)
        {
            fail(QStringLiteral("XML formats differ in %1 and %2.").arg(_entry, path));
        }
        if (format.isEmpty() && !file_format.isEmpty())
        {
            root.setAttribute("BTCPP_format", file_format);
        }
        for (auto tree = file_root.firstChildElement("BehaviorTree"); !tree.isNull(); tree = tree.nextSiblingElement("BehaviorTree"))
        {
            root.appendChild(combined.importNode(tree, true));
        }
        const auto file_models = file_root.firstChildElement("TreeNodesModel");
        for (auto model = file_models.firstChildElement(); !model.isNull(); model = model.nextSiblingElement())
        {
            const auto id = model.attribute("ID");
            if (_model_files.value(id) == path)
            {
                models.appendChild(combined.importNode(model, true));
            }
        }
    }
    if (root.attribute("main_tree_to_execute").isEmpty())
    {
        const auto first_tree = root.firstChildElement("BehaviorTree");
        if (!first_tree.isNull())
        {
            const auto first_source = _sources.value(_tree_files.value(treeName(first_tree))).document.documentElement();
            root.setAttribute("main_tree_to_execute",
                              first_source.attribute("main_tree_to_execute", treeName(first_tree)));
        }
    }
    root.appendChild(models);
    return combined;
}

void TreeProject::captureBaseline(const QDomDocument& editor_document)
{
    _baseline = editor_document;
}

void TreeProject::renameTree(const QString& old_name, const QString& new_name)
{
    if (_tree_files.contains(old_name))
    {
        _tree_files.insert(new_name, _tree_files.take(old_name));
    }
}

void TreeProject::moveTree(const QString& tree, const QString& path)
{
    const auto destination = canonicalPath(path);
    if (!_sources.contains(destination) && QFileInfo::exists(destination))
    {
        fail(QStringLiteral("The destination already exists outside the project: %1").arg(destination));
    }
    _tree_files.insert(tree, destination);
}

void TreeProject::save(const QDomDocument& editor_document)
{
    const auto editor_root = editor_document.documentElement();
    const auto editor_models = editor_root.firstChildElement("TreeNodesModel");
    const auto old_root = _baseline.documentElement();
    const auto old_models = old_root.firstChildElement("TreeNodesModel");
    const auto new_main = editor_root.attribute("main_tree_to_execute");

    QMap<QString, QDomDocument> output;
    for (const auto& path : _paths)
    {
        output.insert(path, _sources.value(path).document.cloneNode(true).toDocument());
    }
    auto entry_root = output[_entry].documentElement();

    for (auto tree = editor_root.firstChildElement("BehaviorTree"); !tree.isNull(); tree = tree.nextSiblingElement("BehaviorTree"))
    {
        const auto target = _tree_files.value(treeName(tree), _entry);
        if (!output.contains(target))
        {
            QDomDocument fresh;
            auto root = fresh.createElement("root");
            if (editor_root.hasAttribute("BTCPP_format"))
            {
                root.setAttribute("BTCPP_format", editor_root.attribute("BTCPP_format"));
            }
            fresh.appendChild(root);
            output.insert(target, fresh);

            auto include = output[_entry].createElement("include");
            include.setAttribute("path", QFileInfo(_entry).absoluteDir().relativeFilePath(target));
            entry_root.appendChild(include);
        }
    }

    for (auto it = output.begin(); it != output.end(); ++it)
    {
        const auto path = it.key();
        auto& doc = it.value();
        auto root = doc.documentElement();
        const auto previous_main = root.attribute("main_tree_to_execute");

        for (auto tree = root.firstChildElement("BehaviorTree"); !tree.isNull();)
        {
            const auto next = tree.nextSiblingElement("BehaviorTree");
            const auto id = treeName(tree);
            if (_tree_files.value(id, _entry) != path || childWithId(editor_root, "BehaviorTree", id).isNull())
            {
                root.removeChild(tree);
            }
            tree = next;
        }

        for (auto tree = editor_root.firstChildElement("BehaviorTree"); !tree.isNull(); tree = tree.nextSiblingElement("BehaviorTree"))
        {
            const auto id = treeName(tree);
            if (_tree_files.value(id, _entry) != path)
            {
                continue;
            }
            auto existing = childWithId(root, "BehaviorTree", id);
            if (existing.isNull())
            {
                root.appendChild(doc.importNode(tree, true));
            }
            else if (!sameContent(tree, childWithId(old_root, "BehaviorTree", id)))
            {
                auto replacement = doc.importNode(tree, true).toElement();
                copyExtraAttributes(existing, replacement, {"ID"});
                root.replaceChild(replacement, existing);
            }
        }
        if (path == _entry && (root.hasAttribute("main_tree_to_execute") ||
                              new_main != old_root.attribute("main_tree_to_execute")))
        {
            root.setAttribute("main_tree_to_execute", new_main);
        }
        else if (path != _entry && !previous_main.isEmpty() &&
                 childWithId(root, "BehaviorTree", previous_main).isNull())
        {
            const auto first_tree = root.firstChildElement("BehaviorTree");
            if (first_tree.isNull())
            {
                root.removeAttribute("main_tree_to_execute");
            }
            else
            {
                root.setAttribute("main_tree_to_execute", treeName(first_tree));
            }
        }

        auto file_models = root.firstChildElement("TreeNodesModel");
        for (auto model = file_models.firstChildElement(); !model.isNull();)
        {
            const auto next = model.nextSiblingElement();
            const auto id = model.attribute("ID");
            auto edited = childWithId(editor_models, {}, id);
            const auto original = childWithId(old_models, {}, id);
            if (edited.isNull() && !original.isNull())
            {
                file_models.removeChild(model);
            }
            else if (!edited.isNull() && !sameContent(edited, original) &&
                     _model_files.value(id, _entry) == path)
            {
                auto replacement = doc.importNode(edited, true).toElement();
                copyExtraAttributes(model, replacement, {"ID"});
                file_models.replaceChild(replacement, model);
            }
            model = next;
        }
        if (path == _entry)
        {
            for (auto model = editor_models.firstChildElement(); !model.isNull(); model = model.nextSiblingElement())
            {
                const auto id = model.attribute("ID");
                if (_model_files.contains(id) || !childWithId(file_models, {}, id).isNull() ||
                    !childWithId(old_models, {}, id).isNull())
                {
                    continue;
                }
                if (file_models.isNull())
                {
                    file_models = doc.createElement("TreeNodesModel");
                    root.appendChild(file_models);
                }
                file_models.appendChild(doc.importNode(model, true));
            }
        }
    }

    // Stage every changed file before replacing any of the originals.
    struct Pending
    {
        QString path;
        QByteArray bytes;
        std::optional<QByteArray> original;
        std::unique_ptr<QSaveFile> file;
    };
    std::vector<Pending> pending;
    auto matchesDisk = [](const QString& path, const std::optional<QByteArray>& expected) {
        QFile file(path);
        if (!expected)
        {
            return !file.exists();
        }
        return file.open(QIODevice::ReadOnly) && file.readAll() == *expected;
    };
    auto stage = [&](const QString& path) {
        const auto source = _sources.value(path);
        const auto edited = output.value(path).toByteArray(4);
        if (_sources.contains(path) && edited == source.document.toByteArray(4))
        {
            return;
        }
        const auto original = _sources.contains(path) ? std::optional<QByteArray>{source.bytes} : std::nullopt;
        if (!matchesDisk(path, original))
        {
            fail(QStringLiteral("%1 changed on disk. Reload the project before saving.").arg(path));
        }
        auto file = std::make_unique<QSaveFile>(path);
        if (!file->open(QIODevice::WriteOnly) || file->write(edited) != edited.size())
        {
            fail(QStringLiteral("Could not write %1: %2").arg(path, file->errorString()));
        }
        pending.push_back({path, edited, original, std::move(file)});
    };
    for (auto it = output.cbegin(); it != output.cend(); ++it)
    {
        if (it.key() != _entry)
        {
            stage(it.key());
        }
    }
    stage(_entry);

    std::vector<const Pending*> committed;
    auto rollback = [&] {
        QStringList unresolved;
        for (auto it = committed.rbegin(); it != committed.rend(); ++it)
        {
            const auto& write = **it;
            if (!matchesDisk(write.path, write.bytes))
            {
                unresolved.append(write.path);
                continue;
            }
            if (!write.original)
            {
                if (!QFile::remove(write.path))
                {
                    unresolved.append(write.path);
                }
                continue;
            }
            QSaveFile restore(write.path);
            if (!restore.open(QIODevice::WriteOnly) ||
                restore.write(*write.original) != write.original->size() || !restore.commit())
            {
                unresolved.append(write.path);
            }
        }
        return unresolved;
    };
    for (auto& write : pending)
    {
        const auto unchanged = matchesDisk(write.path, write.original);
        if (!unchanged || !write.file->commit())
        {
            auto message = QStringLiteral("Could not save %1. %2").arg(
                write.path, unchanged ? write.file->errorString() : QStringLiteral("It changed on disk."));
            const auto unresolved = rollback();
            if (!unresolved.isEmpty())
            {
                message += QStringLiteral("\nReload the project and check these files: %1")
                               .arg(unresolved.join(", "));
            }
            fail(message);
        }
        committed.push_back(&write);
    }

    for (const auto& write : pending)
    {
        if (!_paths.contains(write.path))
        {
            _paths.append(write.path);
        }
        _sources.insert(write.path, {output.value(write.path), write.bytes});
    }
    for (auto model = editor_models.firstChildElement(); !model.isNull(); model = model.nextSiblingElement())
    {
        const auto id = model.attribute("ID");
        if (!_model_files.contains(id))
        {
            _model_files.insert(id, _entry);
        }
    }
    captureBaseline(editor_document);
}
