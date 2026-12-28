# Artist Tools for UNIGINE

Level design tools for the **UNIGINE 2.22 Editor**. Open **Windows → Artist Tools** to get started.

[UNIGINE Store](https://store.unigine.com/en/publisher/1ee19a48-e62a-6d86-8136-9d637c69bc0c) · [Video overview — Part 1](https://www.youtube.com/watch?v=lC9pwmAlltY) · [Part 2](https://www.youtube.com/watch?v=L-KC0PTh6I8) · [Build from source](docs/BUILDING.md)

![Fence following an editable curve in UNIGINE, with Path Placer control points visible](docs/images/path-placer.png)

## What you can do

| Tool | Use it to… |
| --- | --- |
| **Object Placer** | Place props with a click, align them to a surface, and vary their rotation and scale. |
| **Path Placer** | Arrange fences, posts, and other repeating objects along an editable curve. |
| **Road** | Build roads, shape the terrain beneath them, and clear vegetation. |
| **Wires** | Place poles along a line or connect existing ones, then generate sagging wires, cables, or chains. |
| **Measure** | Measure distances and angles, sample colors, and check PBR materials. |
| **Unpack Clutter** | Convert World Clutter, Mesh Clutter, and Mesh Cluster into regular nodes you can edit individually. |
| **Baker** | Bake albedo, shading, normals, and optional emission from detailed models onto a low-poly UV layout. |
| **Physics Drop** | Drop objects, pour them with a brush, or drag them into piles. |
| **Collisions** | Generate collision shapes for clusters, clutter, and block-based levels. |

In **Cluster Paint**, save brush settings as presets to reuse them in the same world.

## Install

Get Artist Tools from the [UNIGINE Store](https://store.unigine.com/en/publisher/1ee19a48-e62a-6d86-8136-9d637c69bc0c) or download the Windows or Linux ZIP from [GitHub Releases](https://github.com/zloy-pingvin/artist_tool_unigine/releases).

For a manual install, extract the ZIP into your project root. Keep both `bin/` and `data/`, including the `.meta` files. Restart the editor and open **Windows → Artist Tools**.

## Start using it

### Place objects on surfaces

Select a `.node`, `.mesh`, or imported model in the Asset Browser, click **Start placing**, then click a surface in the viewport. Press **Esc** to stop.

Enable **Normal Orientation** to follow the surface, or randomize rotation and scale for variation. Hold the mouse button to slide a newly placed object across the surface; use the wheel while holding it to rotate. **Shift + mouse wheel** cycles through assets of the same type in the folder.

![Props placed around a curved surface and aligned to its normals with Object Placer](docs/images/object-placer.png)

### Build a fence or a row of objects

1. In **Path Placer**, click **New Path** and click surfaces to add points. Press **Esc** to finish.
2. Select assets in the Asset Browser and click **Add Selected Assets**.
3. Set their lengths and repeat counts, then click **Fill Path**.

Move the points to reshape the path. With **Live Update** enabled, the objects follow. Use corner points for sharp turns, **Closed Loop** for a loop, and **Start / End** assets for things like end posts. Paths are saved with the world, so you can return to them later.

![Fence following an editable curve in UNIGINE, with Path Placer control points visible](docs/images/path-placer.png)

### Build a road

Click **New Road**, place points, and press **Esc**. Choose a preset or set the width and material, then click **Generate**. Enable **Viewport Overlay** to switch roads, edit points, and generate directly in the viewport.

- **Mesh** and **Decal** follow the curve. Adjust width and roll per point for wider sections and banked turns.
- **Bent Mesh** repeats a source mesh along the curve with optional start and end pieces.
- **Decal + Terrain** writes heights and material masks to a dedicated Landscape Layer Map (LMap). Preview the slope in **Terrain Smoothing**. Draw a cross-section in **Surface Profile** or use **Capture Profile** to sample the terrain between two points.

**Vegetation Cutout** clears MeshCluster and MeshClutter along the road. After merging cluster edits, use **Recut All Roads** to clear the roads again without rebuilding them. **Restore All** brings back stored MeshCluster instances. Keep `tools/artist_tool/cutouts/` under version control so others can restore them too.

<img width="1367" height="802" alt="image" src="https://github.com/user-attachments/assets/7c896171-049a-4cbc-bf46-1af01f6d2637" />

<img width="1297" height="538" alt="image" src="https://github.com/user-attachments/assets/1bedfa1e-0779-4fe8-9fb2-ab6cff377d26" />

### Hang wires between poles

In **Wires**, click **New Line** and place points, or use **Connect Poles** with existing poles. Add dummy nodes named `wire_1`, `wire_2`, and so on to each pole. Matching names define the connections.

Choose **Cross**, **Ribbon**, **Tube**, or **Mesh**. Adjust sag, twist, and attachment offsets, then click **Generate**.

<img width="1267" height="868" alt="image" src="https://github.com/user-attachments/assets/c246bfe0-721b-4ed2-967e-9a668e9733f2" />

### Measure objects and check materials

- **Object Measure** measures distances and angles or places a person for scale. Tap **Ctrl** to switch between surface and vertex snapping.
- **Color Measure** samples albedo, metalness, and roughness at a pixel or across a 5×5 area.
- In **PBR Validator**, click **Check Visible** to find materials whose albedo falls outside the selected range.

<img width="1089" height="565" alt="image" src="https://github.com/user-attachments/assets/bbd42b6a-a2a5-4afd-9fc7-52573576f045" />

### Edit clutter and collisions

**Unpack Clutter** turns clutter and cluster instances into editable nodes. Choose whether to keep, disable, or delete the originals.

In **Collisions → Clusters**, select a MeshCluster or MeshClutter, choose a node with collision shapes under **Shapes From**, and click **Create Shapes**. Use **Split / Unite** to group shapes by grid cell or merge them again.

### Bake textures

In **Baker → Models**, add the high-poly and low-poly nodes. Give the low-poly mesh a unique UV0 layout, choose the maps and resolution, check the cage with **Show Cage**, then click **Bake**.

Use **As rendered** for layered materials and material graphs. Baker saves the textures and `<name>_baked.mat` beside the low-poly mesh and protects source textures from being overwritten.

### Drop and pour objects with physics

**Drop Selected** settles objects onto surfaces. Use **Brush** to pour assets and **Drag** to move them into piles. The simulation runs only during placement.

![Cans, boxes, traffic cones, and barrels piled up by the Physics Drop brush, with more objects falling from its green ring](docs/images/physics-drop.png)

Press **Space** to pause, **Enter** to apply, or **Esc** to cancel. Save new objects as nodes or mesh clusters. **Remove Hidden** removes objects inside a pile, so leave it off if you plan to move the pile later.

## Shortcuts and settings

- **Ctrl+Shift+F** or **Show Asset in Asset Browser** opens the selected node’s asset in the Asset Browser.
- **Road**, **Path Placer**, and **Wires** each save a shared parent for new curves in the world. Moving an existing curve to another parent or layer keeps it there when you regenerate.
- The interface follows the editor language (English or Russian). Hover over a control for help.

## Author and license

By **zloy_pingvin** · [Telegram](https://t.me/zloytux)

Plugin source: [MIT License](LICENSE). The UNIGINE SDK is not included and has its own license.
