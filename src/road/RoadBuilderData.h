#pragma once

#include "RoadBuilder.h"
#include "GeneratedFiles.h"

namespace ArtistTool::RoadDetail
{
inline constexpr char ROOT_NODE_NAME[] = "road";
inline constexpr char MESH_NODE_NAME[] = "mesh";
inline constexpr char DEFAULT_FOLDER_NAME[] = "roads";

// Names of the node data the tool keeps its state in: the settings, and what the last
// Generate did - the files it wrote, the name and the folder they got, and what the
// road was like then.
inline constexpr char SETTINGS_DATA[] = "artist_tool_road";
inline constexpr char FILES_DATA[] = "artist_tool_road_files";
// The GUIDs of those files, line by line: a file moved away and another one put at its
// path is not taken for one of them.
inline constexpr char FILE_GUIDS_DATA[] = "artist_tool_road_file_guids";
inline constexpr char BASE_NAME_DATA[] = "artist_tool_road_base";
inline constexpr char FOLDER_DATA[] = "artist_tool_road_folder";
inline constexpr char STATE_DATA[] = "artist_tool_road_state";
// What the pieces made by the last Generate are: "mesh", "decal" or "bent:" and the
// asset bent. Pieces of another kind are not kept by the next Generate.
inline constexpr char KIND_DATA[] = "artist_tool_road_kind";
// The ID of the road whose files these are: a road copied by the editor (Duplicate,
// Copy / Paste) takes the data of the original, and must not write or remove the
// files of the original.
inline constexpr char OWNER_DATA[] = "artist_tool_road_owner";

// The data of the last Generate, for the helpers of common/GeneratedFiles.
inline constexpr GeneratedData ROAD_GENERATED_DATA{FILES_DATA, FILE_GUIDS_DATA, BASE_NAME_DATA, FOLDER_DATA, OWNER_DATA};

// Older builds may have saved a layer with a temporary preview flag.
inline constexpr char HIDDEN_DATA[] = "artist_tool_hidden";

bool material_suits(const Unigine::MaterialPtr &material, Unigine::Node::TYPE piece_type);
Unigine::MaterialPtr default_road_material(bool decal);
bool is_piece(const Unigine::NodePtr &node);
QByteArray state_hash(const QByteArray &state);
QJsonObject settings_to_json(const RoadSettings &settings);
} // namespace ArtistTool::RoadDetail
