#include "GeneratedFiles.h"
#include "Localization.h"
#include "UndoActions.h"

#include "NodeData.h"
#include "PlaceableAsset.h"
#include <UnigineNodes.h>
#include <UnigineRender.h>
#include <UnigineXml.h>

#include <editor/UnigineActions.h>
#include <editor/UnigineAssetManager.h>
#include <editor/UnigineUndo.h>

#include <UnigineDecals.h>
#include <UnigineEngine.h>
#include <UnigineFileSystem.h>
#include <UnigineLog.h>
#include <UnigineObjects.h>
#include <UnigineWorld.h>

#include <QByteArrayView>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <utility>

using namespace Unigine;
using ::UnigineEditor::AssetManager;

namespace ArtistTool
{

namespace
{

QString guid_text(const UGUID &guid)
{
	return guid.isValid() ? QString::fromUtf8(guid.makeString().get()) : QString();
}

// What stands between the node and the world in the data of the owner.
const char OWNER_WORLD_SEPARATOR = '|';

// The world that is open, by its path; empty while it has no file.
QString world_path()
{
	return QString::fromUtf8(World::getPath());
}

// By the GUID of its file, which stays when the file is moved or renamed and is another one in
// a copy of the world; by its path while it has no GUID.
QString world_id()
{
	const QString path = world_path();
	const QString guid = path.isEmpty() ? QString() : guid_text(FileSystem::getGUID(path.toUtf8().constData()));
	return guid.isEmpty() ? path : guid;
}

// "<ID of the root>|<world>", or only the ID (from a build that did not keep the world, or from
// a world that had no file then): the files are the root's in whatever world it is. A copy of a
// world has the nodes with the IDs of the original and their data: the files are of the root in
// the world that made them, and the other one gets its own.
bool is_owner(const NodePtr &root, const QString &owner)
{
	if (owner.section(QLatin1Char(OWNER_WORLD_SEPARATOR), 0, 0) != QString::number(root->getID()))
		return false;
	const QString world = owner.section(QLatin1Char(OWNER_WORLD_SEPARATOR), 1);
	return world.isEmpty() || world == world_id() || world == world_path();
}

// What a world on the disk uses: all it refers to by GUID, the meshes it has by path (from before
// GUIDs), and what its file was like when it was read.
struct WorldOnDisk
{
	qint64 size{-1};
	QDateTime modified;
	QSet<QByteArray> used;
};

// A world is read once, and again only when its file has changed: to read them all for every Generate
// would be felt in a big project.
QHash<QString, WorldOnDisk> worlds_on_disk;

bool read_world(const QString &file, WorldOnDisk &world)
{
	// Scan ordinary XML in-place. Large projects have thousands of .node
	// files. Only binary XML needs a full decode through the engine.
	QFile input(file);
	if (!input.open(QIODevice::ReadOnly) || input.size() <= 0) return false;
	const qint64 size = input.size();
	const auto *mapped = input.map(0, size);
	const QByteArray bytes = mapped ? QByteArray() : input.readAll();
	if (!mapped && (input.error() != QFileDevice::NoError || bytes.size() != size)) return false;
	QByteArrayView text = mapped ? QByteArrayView(reinterpret_cast<const char *>(mapped), size) : QByteArrayView(bytes);
	String decoded;
	const auto header = text.first(qMin(qsizetype(512), text.size()));
	if (!(header.contains("<?xml") || header.contains("<nodes") || header.contains("<world"))
		|| !(text.contains("</nodes>") || text.contains("</world>")))
	{
		const auto xml = Xml::create();
		if (!xml->load(file.toUtf8().constData())) return false;
		decoded = xml->getSubTree();
		if (decoded.empty()) return false;
		text = QByteArrayView(decoded.get(), decoded.size());
	}
	world.used.clear();

	const QByteArrayView guid_mark("guid://");
	const qsizetype guid_length = UGUID::HASH_SIZE;
	for (qsizetype at = text.indexOf(guid_mark); at >= 0; at = text.indexOf(guid_mark, at))
	{
		at += guid_mark.size();
		world.used.insert(text.sliced(at, qMin(guid_length, text.size() - at)).toByteArray().toLower());
	}
	const QByteArrayView mesh_mark("<mesh_name>");
	for (qsizetype at = text.indexOf(mesh_mark); at >= 0; at = text.indexOf(mesh_mark, at))
	{
		at += mesh_mark.size();
		const qsizetype value_end = text.indexOf('<', at);
		if (value_end < 0) return false;
		world.used.insert(text.sliced(at, value_end - at).toByteArray().trimmed().toLower());
	}
	return true;
}

// The other worlds of the project that use the files. The list of them is the editor's, so that the
// folders of the project are not walked through.
void find_in_other_worlds(const QHash<QString, QString> &path_of_guid, QSet<QString> &used, const NodePtr &root)
{
	// The root's own layer is already covered by the live scene traversal.
	QSet<QString> live_layers;
	for (auto parent = root ? root->getParent() : NodePtr(); parent; parent = parent->getParent())
		if (const auto layer = checked_ptr_cast<NodeLayer>(parent))
		{
			const auto id = guid_text(FileSystem::getGUID(layer->getNodePath()));
			if (!id.isEmpty()) live_layers.insert(id);
		}
	const QString open_path = world_path();
	const QString open_id = world_id();
	QHash<QByteArray, QString> candidates;
	for (auto it = path_of_guid.cbegin(); it != path_of_guid.cend(); ++it)
	{
		candidates.insert(it.key().toUtf8().toLower(), it.value());
		candidates.insert(it.value().toUtf8().toLower(), it.value());
	}
	QElapsedTimer timer;
	timer.start();
	int num_read = 0;

	const Vector<String> assets = AssetManager::getAssetPaths();
	for (const String &asset : assets)
	{
		const QString relative = QString::fromUtf8(asset.get());
		if (!relative.endsWith(".world", Qt::CaseInsensitive) && !relative.endsWith(".node", Qt::CaseInsensitive))
			continue;
		const auto id = guid_text(FileSystem::getGUID(asset.get()));
		if (live_layers.contains(id) || (!open_path.isEmpty()
			&& (relative.compare(open_path, Qt::CaseInsensitive) == 0 || (!id.isEmpty() && id == open_id))))
			continue;

		const QString file = QString::fromUtf8(FileSystem::getAbsolutePath(asset.get()).get());
		const QFileInfo info(file);
		auto &world = worlds_on_disk[file];
		if (!info.exists() || world.size != info.size() || world.modified != info.lastModified())
		{
			if (!info.exists() || !read_world(file, world))
			{
				worlds_on_disk.remove(file);
				Log::warning("Artist Tools: cannot verify references in %s, existing meshes protected.\n",asset.get());
				for (const auto &path : path_of_guid) used.insert(path);
				return;
			}
			world.size = info.size();
			world.modified = info.lastModified();
			++num_read;
		}
		if (world.used.size() < candidates.size())
		{
			for (const auto &reference : std::as_const(world.used))
			{
				const auto match = candidates.constFind(reference);
				if (match != candidates.cend()) used.insert(match.value());
			}
		}
		else
			for (auto it = candidates.cbegin(); it != candidates.cend(); ++it)
				if (world.used.contains(it.key())) used.insert(it.value());
		if (used.size() == path_of_guid.size()) break;
	}
	if (num_read > 0)
		Log::message("Artist Tools: read %d world/node files to see what uses the generated meshes, %.2f s\n", num_read, double(timer.elapsed()) / 1000.0);
}

} // namespace

QString fileNameOf(const QString &name, const QString &fallback)
{
	QString result;
	for (const QChar c : name)
		result += (c.isLetterOrNumber() && c.unicode() < 128) || c == QLatin1Char('-') ? c : QLatin1Char('_');
	return result.isEmpty() ? fallback : result;
}

QString assetFile(const QString &folder, const QString &base, int piece)
{
	const QString name = QString::fromUtf8("%1_%2.mesh").arg(base).arg(piece, 2, 10, QLatin1Char('0'));
	return folder.isEmpty() ? name : folder + QLatin1Char('/') + name;
}

QString dataPath()
{
	QString path = QDir::fromNativeSeparators(QString::fromUtf8(Engine::get()->getDataPath()));
	if (!path.endsWith(QLatin1Char('/')))
		path += QLatin1Char('/');
	return path;
}

UGUID guidOf(const QString &text)
{
	return text.isEmpty() ? UGUID() : UGUID(text.toUtf8().constData());
}

QString defaultGeneratedFolder(const char *name)
{
	const QString world = QDir::fromNativeSeparators(QString::fromUtf8(FileSystem::getVirtualPath(World::getPath()).get()));
	const QString folder = QFileInfo(world).path();
	return world.isEmpty() || folder == "." || QDir::isAbsolutePath(folder)
		? QString::fromUtf8(name) : folder + '/' + QString::fromUtf8(name);
}

QString generatedFolderFromDisk(const QString &absolute_path)
{
	const auto folder = QDir(dataPath()).relativeFilePath(QDir::fromNativeSeparators(absolute_path));
	if (QDir::isAbsolutePath(folder) || folder == ".." || folder.startsWith("../")) return {};
	return folder;
}

bool showGeneratedAsset(const NodePtr &root, const char *files)
{
	for (const auto &file : dataString(root, files).split('\n', Qt::SkipEmptyParts))
		if (showAssetInBrowser(AssetManager::getAssetGUIDFromPath(file.toUtf8().constData()))) return true;
	return false;
}

bool writeMeshFiles(const QString &folder, const QString &base, const QVector<MeshPtr> &meshes,
	MeshFileHistory &history, QStringList &files, QString &error)
{
	QSet<QString> fresh;
	const auto give_up = [&](const QString &file) {
		bool ok = history.restore(false, true);
		for (const auto &written : fresh)
		{
			if (AssetManager::isAsset(written.toUtf8().constData()))
				ok &= AssetManager::removeAssetSync(written.toUtf8().constData());
			else if (QFileInfo::exists(dataPath()+written))
				ok &= QFile::remove(dataPath()+written);
		}
		error = uiText("Cannot save or import %1.", "Не удалось записать или импортировать %1.").arg(file);
		if (!ok) error += uiText(" File rollback incomplete. Check the log.", " Не все файлы восстановлены. Проверьте лог.");
		return false;
	};
	for (int piece = 0; piece < meshes.size(); ++piece)
	{
		const auto file = assetFile(folder, base, piece);
		const bool replacing = QFileInfo::exists(dataPath()+file);
		if (replacing)
		{
			if (!AssetManager::isAsset(file.toUtf8().constData()) || !history.before(file)) return give_up(file);
		}
		else fresh.insert(file);
		if (!meshes[piece]->save((dataPath()+file).toUtf8().constData())
			|| (replacing && !history.after(file))) return give_up(file);
		files.append(file);
	}
	for (const auto &file : files)
	{
		const auto path = file.toUtf8();
		if (fresh.contains(file) && !AssetManager::importAssetSync(path.constData())) return give_up(file);
		const auto id = AssetManager::getAssetGUIDFromPath(path.constData());
		if (!id.isValid() || FileSystem::guidToPath(id).empty()) return give_up(file);
	}
	for (const auto &file : files)
		if (!fresh.contains(file)) Render::reloadResource(file.toUtf8().constData());
	return true;
}

QStringList fileGuids(const QStringList &paths)
{
	QStringList guids;
	for (const QString &path : paths)
		guids.append(guid_text(AssetManager::getAssetGUIDFromPath(path.toUtf8().constData())));
	return guids;
}

QStringList ownFiles(const QStringList &paths, const QStringList &guids)
{
	QStringList own;
	for (int i = 0; i < paths.size(); ++i)
	{
		const QString remembered = i < guids.size() ? guids[i] : QString();
		if (!remembered.isEmpty() && guid_text(AssetManager::getAssetGUIDFromPath(paths[i].toUtf8().constData())) == remembered)
			own.append(paths[i]);
	}
	return own;
}

QSet<QString> filesUsedOutside(const QStringList &paths, const NodePtr &root)
{
	QSet<QString> used;
	QHash<QString, QString> path_of_guid;
	for (const QString &path : paths)
	{
		const QString guid = guid_text(AssetManager::getAssetGUIDFromPath(path.toUtf8().constData()));
		if (!guid.isEmpty())
			path_of_guid.insert(guid, path);
	}
	if (path_of_guid.isEmpty())
		return used;

	const int root_id = root ? root->getID() : -1;
	// The content of the node references too: a mesh of the road may be in a .node the
	// world has as a reference.
	Vector<NodePtr> nodes;
	World::getNodes(nodes, true, false);
	for (const NodePtr &node : nodes)
	{
		if (!node || node.isDeleted())
			continue;
		const char *mesh = nullptr;
		switch (node->getType())
		{
			case Node::OBJECT_MESH_STATIC: mesh = checked_ptr_cast<ObjectMeshStatic>(node)->getMeshPath(); break;
			case Node::OBJECT_MESH_CLUSTER: mesh = checked_ptr_cast<ObjectMeshCluster>(node)->getMeshPath(); break;
			case Node::OBJECT_MESH_CLUTTER: mesh = checked_ptr_cast<ObjectMeshClutter>(node)->getMeshPath(); break;
			case Node::OBJECT_MESH_SPLINE_CLUSTER: mesh = checked_ptr_cast<ObjectMeshSplineCluster>(node)->getMeshPath(); break;
			case Node::DECAL_MESH: mesh = checked_ptr_cast<DecalMesh>(node)->getMeshPath(); break;
			default: break;
		}
		if (!mesh || !*mesh)
			continue;
		const auto it = path_of_guid.constFind(guid_text(FileSystem::getGUID(mesh)));
		if (it == path_of_guid.constEnd())
			continue;
		// Inside the root itself: its own piece.
		bool inside = false;
		for (NodePtr n = node; n && !inside; n = n->getParent())
			inside = n->getID() == root_id;
		if (!inside)
			used.insert(it.value());
	}

	find_in_other_worlds(path_of_guid, used, root);
	return used;
}

QStringList ownGeneratedFiles(const NodePtr &root, const GeneratedData &data, bool *own)
{
	const QString owner = dataString(root, data.owner);
	const bool own_files = owner.isEmpty() || is_owner(root, owner);
	if (own)
		*own = own_files;
	if (!own_files)
		return QStringList();
	QStringList files = ownFiles(dataString(root, data.files).split(QLatin1Char('\n'), Qt::SkipEmptyParts),
		dataString(root, data.guids).split(QLatin1Char('\n')));
	const QSet<QString> shared = filesUsedOutside(files, root);
	files.removeIf([&shared](const QString &file) { return shared.contains(file); });
	return files;
}

QString pickBaseName(const NodePtr &root, const GeneratedData &data, bool own, const QString &folder,
	const QString &name, int num_pieces, const QStringList &own_files)
{
	const QSet<QString> owned(own_files.cbegin(), own_files.cend());
	const auto free_name = [&](const QString &base) {
		for (int piece = 0; piece < num_pieces; ++piece)
		{
			const QString file = assetFile(folder, base, piece);
			if (owned.contains(file))
				continue;
			if (AssetManager::isExist(file.toUtf8().constData()) || QFileInfo::exists(dataPath() + file))
				return false;
		}
		return true;
	};
	QString base = own && dataString(root, data.folder) == folder ? dataString(root, data.base) : QString();
	if (!base.isEmpty() && free_name(base))
		return base;
	base = name;
	for (int i = 2; !free_name(base); ++i)
		base = QString::fromUtf8("%1_%2").arg(name).arg(i);
	return base;
}

QStringList generatedFileList(const QStringList &written, const QStringList &old_files)
{
	QStringList all = written;
	QSet<QString> seen(written.begin(), written.end());
	for (const QString &file : old_files)
	{
		if (!seen.contains(file) && AssetManager::isAsset(file.toUtf8().constData()))
		{
			seen.insert(file);
			all.append(file);
		}
	}
	return all;
}

void setGeneratedData(SetNodeDataAction *action, const NodePtr &root, const GeneratedData &data,
	const QStringList &files, const QString &base, const QString &folder)
{
	action->set(root, data.files, files.join(QLatin1Char('\n')).toUtf8());
	action->set(root, data.guids, fileGuids(files).join(QLatin1Char('\n')).toUtf8());
	action->set(root, data.base, base.toUtf8());
	action->set(root, data.folder, folder.toUtf8());
	QByteArray owner = QByteArray::number(root->getID());
	const QString world = world_id();
	if (!world.isEmpty())
		owner += OWNER_WORLD_SEPARATOR + world.toUtf8();
	action->set(root, data.owner, owner);
}

void GenerationAction::add(::UnigineEditor::Action *step)
{
	std::unique_ptr<::UnigineEditor::Action> owned(step);
	if (!step->validate()) return;
	step->apply();
	steps_.emplace_back(std::move(owned));
}

bool GenerationAction::ready() const
{
	return std::all_of(steps_.begin(), steps_.end(), [](const auto &step) { return step->validate(); });
}

void GenerationAction::restoreNodes(bool after)
{
	if (after)
		for (const auto &step : steps_) step->redo();
	else
		for (auto i = steps_.rbegin(); i != steps_.rend(); ++i) (*i)->undo();
	applied_ = after;
}

void GenerationAction::undo()
{
	if (applied_ && ready() && files.restore(false)) restoreNodes(false);
}

void GenerationAction::redo()
{
	if (!applied_ && ready() && files.restore(true)) restoreNodes(true);
}

void commitGenerate(GenerationAction &edit, const QVector<NodePtr> &kept, const QVector<PieceState> &kept_before,
	const QVector<Math::Mat4> &kept_transforms, const Vector<NodePtr> &created, const Vector<NodePtr> &removed,
	SetNodeDataAction *data)
{
	SetPiecesAction *pieces = new SetPiecesAction;
	for (int i = 0; i < kept.size(); ++i)
		pieces->add(kept[i], kept_before[i]);

	using namespace ::UnigineEditor;
	if (pieces->isEmpty())
		delete pieces;
	else
		edit.add(pieces);
	for (int i = 0; i < kept.size(); ++i)
	{
		if (kept[i]->getWorldTransform() != kept_transforms[i])
			edit.add(new SetNodeTransformAction(kept[i], kept_transforms[i]));
	}
	if (created.size())
		edit.add(new CreateNodesAction(created));
	if (removed.size())
		edit.add(new RemoveNodesAction(removed));
	edit.add(data);
}

} // namespace ArtistTool
