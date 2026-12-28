#include "RoadBuilderData.h"
#include "RoadCutout.h"
#include "RoadLayer.h"
#include "Localization.h"
#include "NodeData.h"
#include "PlaceableAsset.h"

#include <editor/UnigineAssetManager.h>
#include <UnigineFileSystem.h>
#include <UnigineMaterials.h>
#include <UnigineMesh.h>
#include <UnigineNodes.h>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QSet>

using namespace Unigine;
using ::UnigineEditor::AssetManager;

namespace ArtistTool
{
namespace RoadDetail
{
// What a road remembers of what it was generated for (see STATE_DATA).
QByteArray state_hash(const QByteArray &state)
{
	return QCryptographicHash::hash(state, QCryptographicHash::Md5).toHex();
}

// Whether the material can be put on the pieces of the kind: a decal material on
// decals, a mesh one on meshes. The engine itself is asked, so a material made with
// the Material Graph is told right too.
bool material_suits(const MaterialPtr &material, Node::TYPE piece_type)
{
	return material && material->isNodeTypeSupported(piece_type);
}

// The materials that come with the plugin (data/plugins/zloy_pingvin/artist_tool/materials), the
// default ones of a road: a mesh and decals.
const char MESH_MATERIAL_GUID[] = "54149052674c7d650318282c8bb2ba36a829f9b0"; // road_mesh
const char DECAL_MATERIAL_GUID[] = "df8fd8c561164abea8d818a3801de3904828d8e9"; // road_decal

// The material of the pieces when none is picked: the one that comes with the plugin, or
// the base one if it is gone from the project.
MaterialPtr default_road_material(bool decal)
{
	const MaterialPtr material = Materials::findMaterialByFileGUID(
		guidOf(QString::fromUtf8(decal ? DECAL_MATERIAL_GUID : MESH_MATERIAL_GUID)));
	if (material_suits(material, decal ? Node::DECAL_MESH : Node::OBJECT_MESH_STATIC))
		return material;
	return Materials::findManualMaterial(decal ? "Unigine::decal_base" : "Unigine::mesh_base");
}

// The name of a material as the Asset Browser shows it: of its asset, not of the runtime
// file (named by GUID); a material without a file, by its own name.
QString material_name(const MaterialPtr &material)
{
	const QString path = material->getFileGUID().isValid()
		? QString::fromUtf8(FileSystem::getVirtualPath(material->getFileGUID()).get()) : QString();
	return path.isEmpty() ? QString::fromUtf8(material->getManualName()) : QFileInfo(path).completeBaseName();
}

// The pieces of a road: the mesh nodes and the decals in its "mesh" node.
bool is_piece(const NodePtr &node)
{
	return node->getType() == Node::OBJECT_MESH_STATIC || node->getType() == Node::DECAL_MESH;
}

MaterialPtr material_of(const NodePtr &piece)
{
	if (piece->getType() == Node::DECAL_MESH)
		return checked_ptr_cast<DecalMesh>(piece)->getMaterial();
	if (piece->getType() == Node::OBJECT_MESH_STATIC)
	{
		ObjectMeshStaticPtr object = checked_ptr_cast<ObjectMeshStatic>(piece);
		return object->getNumSurfaces() > 0 ? object->getMaterial(0) : MaterialPtr();
	}
	return MaterialPtr();
}

String mesh_path_of(const NodePtr &piece)
{
	if (piece->getType() == Node::DECAL_MESH)
		return String(checked_ptr_cast<DecalMesh>(piece)->getMeshPath());
	if (piece->getType() == Node::OBJECT_MESH_STATIC)
		return String(checked_ptr_cast<ObjectMeshStatic>(piece)->getMeshPath());
	return String();
}

void set_mesh_path(const NodePtr &piece, const String &path)
{
	if (mesh_path_of(piece) == path)
		return;
	if (piece->getType() == Node::DECAL_MESH)
		checked_ptr_cast<DecalMesh>(piece)->setMeshPath(path.get());
	else if (piece->getType() == Node::OBJECT_MESH_STATIC)
		checked_ptr_cast<ObjectMeshStatic>(piece)->setMeshPath(path.get());
}

} // namespace RoadDetail
using namespace RoadDetail;

////////////////////////////////////////////////////////////////////////////////
// Material and folder.
////////////////////////////////////////////////////////////////////////////////
bool RoadBuilder::takeMaterial(const Vector<UGUID> &guids)
{
	if (!hasRoad())
	{
		report(MSG_WARNING, uiText("Create a road or select an existing one first.", "Сначала создайте дорогу или выделите существующую."));
		return false;
	}
	for (const UGUID &guid : guids)
	{
		// A .mat asset, or a material made by the import of another asset, or a material
		// of the Materials window.
		UGUID file_guid;
		const String asset_path = AssetManager::getAssetPathFromGUID(guid);
		if (!asset_path.empty() && QFileInfo(QString::fromUtf8(asset_path.get())).suffix().toLower() == QLatin1String("mat"))
			file_guid = AssetManager::getAssetGUIDFromPath(asset_path);
		else if (extensionOf(guid) == QLatin1String("mat"))
			file_guid = guid;
		MaterialPtr material = file_guid.isValid() ? Materials::findMaterialByFileGUID(file_guid) : MaterialPtr();
		if (!material)
			material = Materials::findMaterialByGUID(guid);
		if (material)
			return take_material(material);
	}
	report(MSG_WARNING, guids.empty() ? uiText("Select a material in the Asset Browser first.", "Сначала выделите материал в Asset Browser.")
		: uiText("That is not a material: pick a material asset.", "Это не материал: выберите ассет материала."));
	return false;
}

bool RoadBuilder::showMaterial() const
{
	// None picked: the default one of the kind, if it is a file of the project.
	UGUID file = guidOf(settings_.material);
	if (!file.isValid())
	{
		if (const MaterialPtr material = default_road_material(isDecalOutput(settings_.output)))
			file = material->getFileGUID();
	}
	if (!hasRoad() || !file.isValid())
		return false;
	const String path = FileSystem::getVirtualPath(file);
	const UGUID asset = path.empty() ? UGUID() : AssetManager::getAssetGUIDFromPath(path);
	return showAssetInBrowser(asset.isValid() ? asset : file);
}

bool RoadBuilder::take_material(const MaterialPtr &material)
{
	// A decal shows only a decal material, a mesh only a mesh one.
	const bool decal = isDecalOutput(settings_.output);
	if (!material_suits(material, decal ? Node::DECAL_MESH : Node::OBJECT_MESH_STATIC))
	{
		report(MSG_WARNING, decal
			? uiText("This material can not be put on a decal: pick a decal material (decal_base, its children or a decal Material Graph).",
				"Этот материал нельзя назначить декали: выберите материал декали (decal_base, его наследники или Material Graph для декали).")
			: uiText("This material can not be put on a mesh: pick a mesh material (mesh_base, its children or a mesh Material Graph).",
				"Этот материал нельзя назначить мешу: выберите материал меша (mesh_base, его наследники или Material Graph для меша)."));
		return false;
	}

	const UGUID file_guid = material->getFileGUID();
	if (!file_guid.isValid())
	{
		report(MSG_WARNING, uiText("This material has no file in the project; pick a material asset.",
			"У этого материала нет файла в проекте; выберите ассет материала."));
		return false;
	}

	// One step of the undo history: the material of the road and of its pieces.
	::UnigineEditor::Undo::begin();
	settings_.material = QString::fromUtf8(file_guid.makeString().get());
	save_settings(true, false);
	apply_material(material);
	::UnigineEditor::Undo::commit();
	report(MSG_INFO, QString());
	notify_changed();
	return true;
}

void RoadBuilder::clearMaterial()
{
	if (!hasRoad())
		return;
	::UnigineEditor::Undo::begin();
	settings_.material.clear();
	save_settings(true, false);
	apply_material(default_road_material(isDecalOutput(settings_.output)));
	::UnigineEditor::Undo::commit();
	notify_changed();
}

void RoadBuilder::apply_decal_settings(SetPiecesAction *pieces)
{
	const NodePtr holder = mesh_node();
	if (!holder)
		return;
	// Pieces of a bent mesh while the road is made into something else: their distances
	// are those of the LODs of their assets, the grid ones would break them.
	const bool foreign_bent = settings_.output != ROAD_OUTPUT_BENT
		&& dataString(root_, KIND_DATA).startsWith(QLatin1String("bent"));
	for (int i = 0, num = holder->getNumChildren(); i < num; ++i)
	{
		const NodePtr piece = holder->getChild(i);
		const PieceState before = pieces ? PieceState::of(piece) : PieceState{};
		if (piece->getType() == Node::OBJECT_MESH_STATIC)
		{
			if (!foreign_bent)
			{
				apply_distances(checked_ptr_cast<Object>(piece));
				if (pieces) pieces->add(piece, before);
			}
			continue;
		}
		if (piece->getType() != Node::DECAL_MESH)
			continue;
		DecalMeshPtr decal = checked_ptr_cast<DecalMesh>(piece);
		decal->setRadius(settings_.decal_depth);
		decal->setMaxVisibleDistance(settings_.decal_visible_distance > 0.0f ? settings_.decal_visible_distance : Math::Consts::INF);
		decal->setMaxFadeDistance(settings_.decal_fade_distance);
		if (pieces) pieces->add(piece, before);
	}
	if (preview_ && !preview_.isDeleted())
		apply_distances(preview_);
	for (const DecalMeshPtr &preview : decal_previews_)
	{
		if (!preview || preview.isDeleted())
			continue;
		preview->setRadius(settings_.decal_depth);
		preview->setMaxVisibleDistance(settings_.decal_visible_distance > 0.0f ? settings_.decal_visible_distance : Math::Consts::INF);
		preview->setMaxFadeDistance(settings_.decal_fade_distance);
	}
}

void RoadBuilder::apply_distances(const ObjectPtr &object) const
{
	if (!object)
		return;
	const bool bent = settings_.output == ROAD_OUTPUT_BENT;
	const QHash<QString, BendSource::Surface> surfaces = bent ? bend_surfaces() : QHash<QString, BendSource::Surface>();
	for (int surface = 0; surface < object->getNumSurfaces(); ++surface)
	{
		// What the surface would be seen to without the setting: always for a grid, the
		// LOD distance of the asset for a bent mesh.
		float visible = Math::Consts::INF;
		float fade = 0.0f;
		const auto it = surfaces.constFind(QString::fromUtf8(object->getSurfaceName(surface)));
		if (it != surfaces.constEnd())
		{
			visible = it->max_visible;
			fade = it->max_fade;
		}
		if (settings_.decal_visible_distance > 0.0f && settings_.decal_visible_distance < visible)
		{
			visible = settings_.decal_visible_distance;
			fade = settings_.decal_fade_distance;
		}
		object->setMaxVisibleDistance(visible, surface);
		object->setMaxFadeDistance(fade, surface);
	}
}

// The pieces of the road get the material at once: no Generate is needed for it.
void RoadBuilder::apply_material(const MaterialPtr &material)
{
	// The preview shows the new material.
	preview_dirty_ = true;
	const NodePtr holder = mesh_node();
	if (!holder || !material)
		return;
	// Not on the pieces of a bent mesh the road was made into before: they keep the
	// materials of their assets.
	if (dataString(root_, KIND_DATA).startsWith(QLatin1String("bent")))
		return;
	SetMaterialsAction *action = new SetMaterialsAction;
	for (int i = 0, num = holder->getNumChildren(); i < num; ++i)
	{
		const NodePtr piece = holder->getChild(i);
		if (is_piece(piece) && material_suits(material, piece->getType()))
			action->set(piece, material->getGUID());
	}
	if (action->isEmpty())
		delete action;
	else
		::UnigineEditor::Undo::apply(action);
}

QString RoadBuilder::getMaterialName() const
{
	const UGUID picked = guidOf(settings_.material);
	if (picked.isValid() && FileSystem::getVirtualPath(picked).empty())
		return uiText("(missing material)", "(материал не найден)");

	// What the pieces of the kind have (it may have been set on them by hand), else the
	// one picked; empty while that is the default one and none is picked.
	const bool decal = isDecalOutput(settings_.output);
	const MaterialPtr material = piece_material(decal ? Node::DECAL_MESH : Node::OBJECT_MESH_STATIC);
	const MaterialPtr fallback = default_road_material(decal);
	if (!material || (!picked.isValid() && fallback && material->getGUID() == fallback->getGUID()))
		return QString();
	return material_name(material);
}

QString RoadBuilder::getDefaultMaterialName() const
{
	const MaterialPtr material = default_road_material(isDecalOutput(settings_.output));
	return material ? material_name(material) : QString();
}

QString RoadBuilder::defaultFolder()
{
	return defaultGeneratedFolder(DEFAULT_FOLDER_NAME);
}

QString RoadBuilder::getFolder() const
{
	return settings_.folder.isEmpty() ? defaultFolder() : settings_.folder;
}

bool RoadBuilder::hasGeneratedFiles() const
{
	return hasRoad() && !dataString(root_, FILES_DATA).isEmpty();
}

bool RoadBuilder::showGeneratedFiles() const
{
	return hasRoad() && showGeneratedAsset(root_, FILES_DATA);
}

bool RoadBuilder::setFolderFromDisk(const QString &absolute_path)
{
	const auto folder = generatedFolderFromDisk(absolute_path);
	if (folder.isEmpty())
	{
		report(MSG_WARNING, uiText("The folder must be inside the data folder of the project.",
			"Папка должна быть внутри папки data проекта."));
		return false;
	}

	RoadSettings settings = settings_;
	settings.folder = folder;
	setSettings(settings);
	report(MSG_INFO, QString());
	return true;
}

////////////////////////////////////////////////////////////////////////////////
// Generate.
////////////////////////////////////////////////////////////////////////////////
MeshPtr RoadBuilder::make_road_mesh(int piece, Math::Vec3 &pivot) const
{
	return make_grid_mesh(grid_.piece_starts[piece], grid_.pieceEnd(piece), pivot, true);
}

MeshPtr RoadBuilder::make_grid_mesh(int first, int last, Math::Vec3 &pivot, bool collision, const RoadGrid *mask) const
{
	const RoadGrid &grid = mask ? *mask : grid_;
	// The piece is put where the middle of its bounds is.
	Math::Vec3 minimum = grid.vertices[grid.index(first, 0)];
	Math::Vec3 maximum = minimum;
	for (int i = first; i <= last; ++i)
	{
		for (int j = 0; j <= grid.columns; ++j)
		{
			minimum = Math::min(minimum, grid.vertices[grid.index(i, j)]);
			maximum = Math::max(maximum, grid.vertices[grid.index(i, j)]);
		}
	}
	pivot = (minimum + maximum) * Math::Scalar(0.5);

	MeshPtr mesh = Mesh::create();
	const int surface = mesh->addSurface(fileNameOf(getRoadName(), QString::fromUtf8(ROOT_NODE_NAME)).toUtf8().constData());
	for (int i = first; i <= last; ++i)
	{
		for (int j = 0; j <= grid.columns; ++j)
		{
			const int index = grid.index(i, j);
			mesh->addVertex(Math::vec3(grid.vertices[index] - pivot), surface);
			if (mask)
			{
				// Only a tangent basis for the decal mesh. No road UV subdivisions.
				mesh->addTexCoord0(Math::vec2(float(j), float(i)), surface);
				continue;
			}
			mesh->addTexCoord0(grid.uvs[index], surface);
			// The second UV channel and the vertex colors the way a mesh imported from
			// a 3D package has them: without them the engine gives every vertex UV1
			// (0, 0) and a black color of zero alpha, and a material that reads them
			// (decal materials do) goes wrong on the road.
			mesh->addTexCoord1(grid.uvs[index], surface);
			mesh->addColor(grid.colors[index], surface);
			mesh->addNormal(grid.normals[index], surface);
		}
	}
	// Two triangles per cell, their diagonals alternating like the cells of a chess
	// board, as in the planes of the engine: the grid bends evenly whichever way the
	// ground slopes.
	const int row = grid.columns + 1;
	for (int i = 0; i < last - first; ++i)
	{
		for (int j = 0; j < grid.columns; ++j)
		{
			const int a = i * row + j;
			const int b = a + 1;
			const int c = a + row;
			const int d = c + 1;
			const int indices[2][6] = {{a, b, d, d, c, a}, {a, b, c, d, c, b}};
			const auto &triangles = indices[(i ^ j) & 1];
			// A narrowing ribbon can end in a single point. Omit the
			// triangle on each collapsed row, including gaps between cuts.
			for (int k = 0; k < 6; k += 3)
			{
				const int edge = k == 0 ? a : c;
				if (mask && grid.vertices[edge] == grid.vertices[edge + 1]) continue;
				for (int v = 0; v < 3; ++v) mesh->addIndex(triangles[k + v], surface);
			}
		}
	}
	if (mask) mesh->createNormals(surface);
	mesh->createTangents(surface);
	mesh->createBounds(surface);
	if (collision)
		mesh->createCollisionData(surface);
	return mesh;
}

MaterialPtr RoadBuilder::piece_material(Node::TYPE type) const
{
	const bool decal = type == Node::DECAL_MESH;
	// The pieces of a grid road, of that kind (a bent piece is a mesh too).
	const QString kind = dataString(root_, KIND_DATA);
	if (kind.isEmpty() || kind == QLatin1String(decal ? "decal" : "mesh"))
	{
		if (const NodePtr holder = mesh_node())
		{
			for (int i = 0, num = holder->getNumChildren(); i < num; ++i)
			{
				const NodePtr piece = holder->getChild(i);
				if (piece->getType() != type)
					continue;
				if (const MaterialPtr material = material_of(piece))
					return material;
				break;
			}
		}
	}
	const MaterialPtr material = Materials::findMaterialByFileGUID(guidOf(settings_.material));
	if (material_suits(material, type))
		return material;
	return default_road_material(decal);
}

bool RoadBuilder::prepare_generation_grid()
{
	// The ground may have changed since the grid was drawn: it is measured anew.
	ground_cache_.clear();
	const bool bent = settings_.output == ROAD_OUTPUT_BENT;
	if (bent)
	{
		// The assets may have changed too.
		bend_sources_.clear();
		bend_errors_.clear();
	}
	const bool terrain = settings_.usesTerrainLayer();
	if (settings_.usesSurfaceProfile())
	{
		QByteArray filter;
		if (snapshot(false,&filter) != grid_state_) rebuild_grid(false);
	}
	if (terrain && (getNumPoints() < 2 || !measure_terrain()))
	{
		report(MSG_ERROR, terrain_error_.isEmpty() ? uiText("Cannot measure the terrain profile.",
			"Не удалось измерить профиль рельефа.") : terrain_error_);
		return false;
	}
	generating_terrain_ = terrain;
	rebuild_grid();
	generating_terrain_ = false;
	if (bent && bend_.isEmpty())
	{
		report(MSG_WARNING, getBendError().isEmpty()
			? uiText("Add the meshes to bend, at least one of them a Pattern.",
				"Добавьте меши для изгиба, хотя бы один - «Паттерн».")
			: getBendError());
		return false;
	}
	if (!canGenerate())
	{
		report(MSG_WARNING, uiText("The road needs at least two points.", "Дороге нужно минимум две точки."));
		return false;
	}
	return true;
}

bool RoadBuilder::generate(int new_map_resolution)
{
	setProfileCapture(-1);
	if (!hasRoad())
	{
		report(MSG_WARNING, uiText("Create a road or select an existing one first.", "Сначала создайте дорогу или выделите существующую."));
		return false;
	}
	if (damaged_settings_)
	{
		report(MSG_ERROR, uiText("Restore the damaged road settings or choose a preset before generating.",
			"Перед генерацией восстановите настройки дороги или выберите пресет."));
		return false;
	}

	// The pieces are generated as they are, shown.
	show_hidden_pieces();
	if (!prepare_generation_grid()) return false;
	const bool bent = settings_.output == ROAD_OUTPUT_BENT;
	const bool terrain = settings_.usesTerrainLayer();
	QString folder = getFolder();
	if (folder == QLatin1String("."))
		folder.clear();
	if (!folder.isEmpty() && !AssetManager::isDirectory(folder.toUtf8().constData())
		&& !AssetManager::createDirectory(folder.toUtf8().constData()))
	{
		report(MSG_ERROR, uiText("Could not create the folder %1.", "Не удалось создать папку %1.").arg(folder));
		return false;
	}

	// The files of a road keep the name they got the first time, in the same folder:
	// a road that is renamed or regenerated overwrites its own files. A copy of a road
	// made by the editor has the data of the original: it gets files of its own and
	// leaves those of the original.
	bool own_files = false;
	const QStringList old_files = ownGeneratedFiles(root_, ROAD_GENERATED_DATA, &own_files);
	const int num_pieces = bent ? int(bend_.piece_starts.size()) : int(grid_.piece_starts.size());
	const bool cutting = settings_.cut_clusters || settings_.cut_clutter;
	const bool make_proxy = !clutter_ribbon_.isEmpty();
	RoadCutout cut;
#ifdef ARTIST_TOOL_DEV_PAGES
	cut.fixture = cutout_fixture_;
#endif
	if (!cut.prepare(root_, cutout_.isEmpty() ? nullptr : &cutout_, &settings_,
		terrain && settings_.terrain_mode == TerrainMode::Auto && settings_.cut_clusters ? &terrain_ : nullptr))
	{
		report(MSG_ERROR, cut.error);
		return false;
	}
	RoadLayer::Plan layer;
	if (!layer.prepare(root_, terrain ? &terrain_ : nullptr, settings_.terrain_layer, folder, new_map_resolution))
	{
		report(MSG_ERROR, layer.error);
		return false;
	}
	const QString base = pickBaseName(root_, ROAD_GENERATED_DATA, own_files, folder,
		fileNameOf(getRoadName(), QString::fromUtf8(ROOT_NODE_NAME)), num_pieces + int(make_proxy), old_files);

	const bool decal = isDecalOutput(settings_.output);
	const Node::TYPE piece_type = decal ? Node::DECAL_MESH : Node::OBJECT_MESH_STATIC;
	// The pieces of another kind than the last Generate made (a mesh road made into a
	// bent one, another asset bent) are not kept: they are of other surfaces.
	QString kind = QString::fromUtf8(decal ? "decal" : "mesh");
	if (bent)
	{
		kind = QString::fromUtf8("bent");
		for (const RoadBendPart &part : settings_.bend_parts)
			kind += QLatin1Char(':') + part.source;
	}
	const QString old_kind = dataString(root_, KIND_DATA);
	const bool same_kind = old_kind == kind || (old_kind.isEmpty() && !bent);
	// The material of a piece made from scratch: the one of the road if it suits the
	// kind of the pieces, else the default one of the kind.
	MaterialPtr material = Materials::findMaterialByFileGUID(guidOf(settings_.material));
	if (!material_suits(material, piece_type))
		material = default_road_material(decal);

	// The pieces the road has are kept, in order: they only get the new geometry (their
	// files are written anew) and their new places, so whatever was set on them by hand
	// - the material first of all - stays. A piece added to a longer road is a copy of
	// the first one, with all of that too. Pieces of the other kind (Mesh <-> Decal)
	// are replaced.
	// Decals are made anew every time, with the material of the one they replace: the
	// engine keeps the projection of a mesh decal per node from its first mesh on, and
	// a copy of a decal shares it with the original - given another mesh, it makes that
	// projection anew for both, and the original is drawn with the triangles of the copy
	// (gaps along the edges, stretched triangles).
	const NodePtr holder = mesh_node();
	QVector<NodePtr> old_pieces;
	NodePtr pattern;
	for (int i = 0, num = holder->getNumChildren(); i < num; ++i)
	{
		const NodePtr child = holder->getChild(i);
		if (child->getType() != piece_type || !same_kind)
			continue;
		old_pieces.append(child);
		if (!pattern)
			pattern = child;
	}
	// What the pieces have now, before their files are written anew: the surfaces of the
	// old mesh are still there to be read. Those of all the pieces: the ones that go away
	// have those files too until then, and Ctrl+Z brings them back.
	QHash<int, PieceState> piece_states;
	for (int i = 0, num = holder->getNumChildren(); i < num; ++i)
	{
		const NodePtr child = holder->getChild(i);
		if (is_piece(child))
			piece_states.insert(child->getID(), PieceState::ofAll(child));
	}
	QVector<PieceState> old_states;
	for (const NodePtr &piece : old_pieces)
		old_states.append(piece_states.value(piece->getID()));
	Vector<NodePtr> created;
	QVector<NodePtr> kept;
	QVector<Math::Mat4> kept_transforms;
	QVector<PieceState> kept_states;
	QStringList files;

	// All the meshes are made first.
	QVector<MeshPtr> meshes;
	QVector<Math::Vec3> pivots;
	for (int piece = 0; piece < num_pieces; ++piece)
	{
		Math::Vec3 pivot;
		meshes.append(bent ? bend_mesh(bend_.piece_starts[piece], bend_.pieceEnd(piece), pivot) : make_road_mesh(piece, pivot));
		pivots.append(pivot);
	}

	Math::Vec3 mask_pivot;
	if (make_proxy)
		meshes.append(make_grid_mesh(0, clutter_ribbon_.stations - 1, mask_pivot, true, &clutter_ribbon_));

	// The files written over are a part of the undo step: Ctrl+Z gives them back what
	// they had. All the files are written first, and the scene is changed only when every
	// one of them is; the editor is kept from picking the files up on its own meanwhile.
	AssetManager::blockAutoRefresh();
	{
		QString error;
		if (!writeMeshFiles(folder, base, meshes, cut.geometry.files, files, error))
		{
			AssetManager::unblockAutoRefresh();
			report(MSG_ERROR, error);
			return false;
		}
	}

	for (int piece = 0; piece < num_pieces; ++piece)
	{
		const QString &file = files[piece];
		const Math::Vec3 &pivot = pivots[piece];
		const UGUID guid = AssetManager::getAssetGUIDFromPath(file.toUtf8().constData());
		const String mesh_path = FileSystem::guidToPath(guid);

		const QString name = QFileInfo(file).completeBaseName();
		// A decal piece that has had this file is kept, with all that was set on it by
		// hand. Any other decal piece is made anew, never cloned and never given another
		// file: the engine keeps the projection of a mesh decal per node from its first mesh
		// on, a copy shares it with the original, and given another mesh it makes that
		// projection anew for both - the original is drawn with the triangles of the copy
		// (gaps along the edges, stretched triangles). A copy of a road made by the editor
		// gets files of its own: its decals are made anew then too.
		const bool keep_decal = decal && piece < old_pieces.size()
			&& FileSystem::getGUID(mesh_path_of(old_pieces[piece]).get()) == guid;
		if (decal && !keep_decal)
		{
			DecalMeshPtr decal_mesh = DecalMesh::create(mesh_path.get());
			decal_mesh->setRadius(settings_.decal_depth);
			// What the piece it replaces had: its material and masks.
			const NodePtr old = piece < old_pieces.size() ? old_pieces[piece] : pattern;
			const MaterialPtr old_material = old ? material_of(old) : MaterialPtr();
			if (old_material || material)
				decal_mesh->setMaterial(old_material ? old_material : material);
			if (old)
			{
				const DecalMeshPtr old_decal = checked_ptr_cast<DecalMesh>(old);
				decal_mesh->setViewportMask(old_decal->getViewportMask());
				decal_mesh->setIntersectionMask(old_decal->getIntersectionMask());
				decal_mesh->setEnabled(old_decal->isEnabled() || old_decal->hasData(HIDDEN_DATA));
			}
			decal_mesh->setName(name.toUtf8().constData());
			decal_mesh->setWorldParent(holder);
			decal_mesh->setWorldTransform(Math::translate(pivot));
			decal_mesh->setShowInEditorEnabledRecursive(true);
			decal_mesh->setSaveToWorldEnabledRecursive(true);
			created.append(decal_mesh);
			continue;
		}
		if (piece < old_pieces.size())
		{
			// A piece that is there: its file has just been written anew and the
			// engine reloads it; it is only moved to its new place below. The surfaces
			// it had keep what was set on them by hand; a bent piece that got a surface
			// it did not have gives it the settings of the asset.
			const NodePtr node = old_pieces[piece];
			const PieceState &before = old_states[piece];
			set_mesh_path(node, mesh_path);
			if (decal)
				checked_ptr_cast<DecalMesh>(node)->setRadius(settings_.decal_depth);
			else if (bent)
				apply_bend_materials(checked_ptr_cast<Object>(node), &before);
			else
			{
				ObjectMeshStaticPtr object = checked_ptr_cast<ObjectMeshStatic>(node);
				for (int s = 0; s < object->getNumSurfaces(); ++s)
				{
					// The surface of a grid piece is named after the road: renamed (or a
					// copy of the road), the one surface is matched by its place.
					const PieceState::Surface *settings = before.surface(object->getSurfaceName(s));
					if (!settings && before.surfaces.size() == 1 && object->getNumSurfaces() == 1)
						settings = &before.surfaces[0];
					if (settings)
					{
						PieceState::putSurface(node, s, *settings);
						PieceState::putExtras(node, s, *settings);
					}
				}
			}
			node->setName(name.toUtf8().constData());
			kept.append(node);
			kept_transforms.append(Math::translate(pivot));
			kept_states.append(before);
			continue;
		}

		NodePtr node;
		if (pattern)
		{
			// The surfaces the first piece has now (its settings were put back above): a
			// new mesh with a surface of another name would get the default material.
			const PieceState first = bent ? PieceState() : PieceState::ofAll(pattern);
			node = pattern->clone();
			set_mesh_path(node, mesh_path);
			if (decal)
				checked_ptr_cast<DecalMesh>(node)->setRadius(settings_.decal_depth);
			else if (!bent && first.surfaces.size() == 1 && node->getType() == Node::OBJECT_MESH_STATIC
				&& checked_ptr_cast<ObjectMeshStatic>(node)->getNumSurfaces() == 1)
			{
				PieceState::putSurface(node, 0, first.surfaces[0]);
				PieceState::putExtras(node, 0, first.surfaces[0]);
			}
		} else if (decal)
		{
			DecalMeshPtr decal_mesh = DecalMesh::create(mesh_path.get());
			decal_mesh->setRadius(settings_.decal_depth);
			if (material)
				decal_mesh->setMaterial(material);
			node = decal_mesh;
		} else
		{
			ObjectMeshStaticPtr object = ObjectMeshStatic::create(mesh_path.get());
			if (material)
				object->setMaterial(material, "*");
			node = object;
		}
		node->setName(name.toUtf8().constData());
		node->setWorldParent(holder);
		node->setWorldTransform(Math::translate(pivot));
		node->setShowInEditorEnabledRecursive(true);
		node->setSaveToWorldEnabledRecursive(true);
		created.append(node);
	}
	DecalMeshPtr proxy;
	if (make_proxy)
	{
		const QByteArray path = files.last().toUtf8();
		const UGUID guid = AssetManager::getAssetGUIDFromPath(path.constData());
		const String mesh_path = FileSystem::guidToPath(guid);
		proxy = DecalMesh::create(mesh_path.get());
		proxy->loadForceRAM();
		proxy->setName("clutter_cutout");
		proxy->setData(cutoutDecalKey, "1");
		proxy->setWorldParent(root_);
		configureCutoutDecal(proxy, mask_pivot, settings_.cut_height, settings_.cut_bit);
		proxy->setShowInEditorEnabled(true);
		proxy->setSaveToWorldEnabled(true);
	}
	AssetManager::unblockAutoRefresh();

	// The pieces of a bent road get the materials of the assets, surface by surface: a
	// piece has the surfaces of the meshes it holds.
	if (bent)
	{
		for (const NodePtr &node : created)
			apply_bend_materials(checked_ptr_cast<Object>(node));
	}

	// The depth and the distances of the decals are those of the settings, also on the
	// pieces that were there and on the new ones; the distances of the meshes too.
	if (!decal)
	{
		for (const NodePtr &node : created)
			apply_distances(checked_ptr_cast<Object>(node));
		for (const NodePtr &node : kept)
			apply_distances(checked_ptr_cast<Object>(node));
	} else
	{
		for (const NodePtr &node : created)
		{
			DecalMeshPtr decal_mesh = checked_ptr_cast<DecalMesh>(node);
			decal_mesh->setMaxVisibleDistance(settings_.decal_visible_distance > 0.0f ? settings_.decal_visible_distance : Math::Consts::INF);
			decal_mesh->setMaxFadeDistance(settings_.decal_fade_distance);
		}
		for (const NodePtr &node : kept)
		{
			DecalMeshPtr decal_mesh = checked_ptr_cast<DecalMesh>(node);
			decal_mesh->setMaxVisibleDistance(settings_.decal_visible_distance > 0.0f ? settings_.decal_visible_distance : Math::Consts::INF);
			decal_mesh->setMaxFadeDistance(settings_.decal_fade_distance);
		}
	}

	// What is in "mesh" and is not a piece of the new road: the pieces the road has
	// got shorter by, and the pieces of the other kind.
	QSet<int> retained;
	for (const auto &piece : kept) retained.insert(piece->getID());
	for (const auto &piece : created) retained.insert(piece->getID());
	Vector<NodePtr> removed;
	for (int i = 0, num = holder->getNumChildren(); i < num; ++i)
	{
		const NodePtr child = holder->getChild(i);
		if (!is_piece(child))
			continue;
		if (!retained.contains(child->getID()))
			removed.append(child);
	}

	// One undo step: the files written over with the pieces that stay, the pieces moved,
	// the new ones in, the extra ones out, and what the road remembers of its Generate.
	SetNodeDataAction *data_action = new SetNodeDataAction;
	setGeneratedData(data_action, root_, ROAD_GENERATED_DATA, generatedFileList(files, old_files), base, folder);
	if (layer.created)
	{
		settings_.terrain_layer = layer.guid;
		settings_.new_terrain_layer = false;
		data_action->set(root_, SETTINGS_DATA, QJsonDocument(settings_to_json(settings_)).toJson(QJsonDocument::Compact));
	}
	data_action->set(root_, STATE_DATA, state_hash(snapshot(true)));
	data_action->set(root_, KIND_DATA, kind.toUtf8());

	// The pieces that come and go are in the step too, as they do not move: when a file is
	// written over, every piece that has it starts the surfaces of a new name from nothing,
	// a removed one and one the undo has taken away as well. Ctrl+Z and Ctrl+Y write the
	// files again, so such a piece gets back what it had each time.
	QVector<NodePtr> step_pieces = kept;
	QVector<PieceState> step_states = kept_states;
	QVector<Math::Mat4> step_transforms = kept_transforms;
	for (const NodePtr &node : removed)
	{
		step_pieces.append(node);
		step_states.append(piece_states.value(node->getID()));
		step_transforms.append(node->getWorldTransform());
	}
	for (const NodePtr &node : created)
	{
		step_pieces.append(node);
		step_states.append(PieceState::ofAll(node));
		step_transforms.append(node->getWorldTransform());
	}
	// What the step of the pieces does not give back, around it (see SetPieceExtrasAction).
	SetPieceExtrasAction *extras_undone = new SetPieceExtrasAction(SetPieceExtrasAction::ON_UNDO);
	SetPieceExtrasAction *extras_redone = new SetPieceExtrasAction(SetPieceExtrasAction::ON_REDO);
	for (int i = 0; i < step_pieces.size(); ++i)
	{
		extras_undone->add(step_pieces[i], step_states[i]);
		extras_redone->add(step_pieces[i], PieceState::ofAll(step_pieces[i]));
	}
	// The mask is a sibling of "mesh", so preview visibility and material edits
	// never touch it. Replace it on every Generate like the visible mesh decals.
	for (int i = 0; i < root_->getNumChildren(); ++i)
	{
		const NodePtr child = root_->getChild(i);
		if (child != proxy && child->hasData(cutoutDecalKey)) removed.append(child);
	}
	if (proxy) created.append(proxy);
	if (layer.created) created.append(layer.created);
	cut.geometry.add(extras_undone);
	commitGenerate(cut.geometry, step_pieces, step_states, step_transforms, created, removed, data_action);
	cut.geometry.add(extras_redone);
	layer.apply(cut,[self = QPointer<RoadBuilder>(this), id = root_->getID(), count = layer.blocks](bool ok) {
		if (!self || !self->hasRoad() || self->root_->getID() != id) return;
		self->report(ok ? MSG_INFO : MSG_ERROR, ok
			? uiText("LMap saved. Blocks updated: %1.", "LMap сохранена. Обновлено блоков: %1.").arg(count)
			: uiText("LMap update failed. Undo Generate and check the map before retrying.",
				"Ошибка записи LMap. Отмените генерацию и проверьте карту перед повтором."));
		self->notify_changed();
	});
	if (!cut.commit())
	{
		if (layer.created) load_settings();
		report(MSG_ERROR, cut.error);
		return false;
	}
	if (layer.created)
	{
		saved_settings_ = QByteArray(root_->getData(SETTINGS_DATA));
		++settings_revision_;
		// A new, initially empty road layer does not change the measured base.
		grid_state_ = snapshot(false, &terrain_filter_state_);
		update_grid_hashes();
	}

	QString summary = uiText("Generated %1 pieces, %2 triangles, in %3.", "Создано кусков: %1, треугольников: %2, папка: %3.")
		.arg(num_pieces).arg(bent ? bend_.triangles : grid_.numTriangles())
		.arg(folder.isEmpty() ? QString::fromUtf8("data") : folder);
	if (layer.blocks)
		summary += uiText(" LMap queued: %1 blocks.", " LMap в очереди на запись, блоков: %1.").arg(layer.blocks);
	else if (terrain)
		summary += uiText(" No height changes.", " Изменений высот нет.");
	if (cutting || cut.restored)
		summary += uiText(" Instances removed: %1, restored: %2. Mesh Clutters: %3.",
			" Убрано экземпляров: %1, возвращено: %2. Клаттеров: %3.").arg(cut.removed).arg(cut.restored).arg(cut.clutters);
	if (!cut.warnings.isEmpty()) summary += "\n" + cut.warnings.join("\n");
	report(cut.warnings.isEmpty() ? MSG_INFO : MSG_WARNING, summary);
	notify_changed();
	return true;
}

} // namespace ArtistTool
