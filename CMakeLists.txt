##==============================================================================
## General.
##==============================================================================
cmake_minimum_required(VERSION 3.19)
project(ArtistToolProject LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED TRUE)
set(CMAKE_CXX_EXTENSIONS FALSE)

set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
set(CMAKE_SKIP_BUILD_RPATH TRUE)
set(CMAKE_INSTALL_RPATH "$ORIGIN")

set(CMAKE_AUTOMOC TRUE)

##==============================================================================
## Variables.
##==============================================================================
# Naming convention for editor plugins (UNIGINE Store requirement):
#   [lib]<VENDOR_NAME><target>_editorplugin[_double]_x64[d].dll/.so
# The "d" (debug) binary is a RelWithDebInfo build: optimized, /MD, with debug
# info, linked against the d-suffixed engine/editor libraries.
option(UNIGINE_DOUBLE "Build against the double precision engine/editor libraries" OFF)
# The Debug tab can show two reference pages for developing the plugin: a
# gallery of UI controls and a browser of the editor's built-in icons. They are
# not a part of a release.
option(ARTIST_TOOL_DEV_PAGES "Build the reference pages of the Debug tab" OFF)
set(vendor_name zloy_pingvin)
set(target artist_tool)

set(binary_name ${vendor_name}${target}_editorplugin)
if (UNIGINE_DOUBLE)
	string(APPEND binary_name "_double")
endif()
string(APPEND binary_name "_x64")

##==============================================================================
## Environment.
##==============================================================================
# Root of the UNIGINE project/SDK providing include/, lib/ and bin/. Defaults
# to the standard in-project location (<project>/source/plugins/<vendor>/<name>).
set(UNIGINE_SDK_PATH "${PROJECT_SOURCE_DIR}/../../../../" CACHE PATH
	"Path to the UNIGINE project or SDK root (must contain include/, lib/, bin/)")
set(UNIGINE_BIN_DIR ${UNIGINE_SDK_PATH}/bin/)
set(UNIGINE_LIB_DIR ${UNIGINE_SDK_PATH}/lib/)
set(UNIGINE_INCLUDE_DIR ${UNIGINE_SDK_PATH}/include/)
# Where the plugin binary is written. Defaults to the plugins folder of the
# project/SDK, from which the editor loads it.
set(ARTIST_TOOL_OUTPUT_DIR "${UNIGINE_BIN_DIR}plugins/${vendor_name}/${target}" CACHE PATH
	"Folder the plugin binary is written to")
set(OUTPUT_PLUGIN_DIR ${ARTIST_TOOL_OUTPUT_DIR})

##==============================================================================
## Dependencies.
##==============================================================================
list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)
find_package(Engine REQUIRED MODULE QUIET)
find_package(Editor REQUIRED MODULE QUIET)

# UNIGINE_QTROOT points to the Qt distribution used by the Editor (6.5.3).
set(QT_ROOT "$ENV{UNIGINE_QTROOT}")
if (QT_ROOT AND EXISTS "${QT_ROOT}")
	list(APPEND CMAKE_PREFIX_PATH ${QT_ROOT})
endif()

# Editor's Debug build uses Release binaries of the Qt framework.
set(temp_map_imported ${CMAKE_MAP_IMPORTED_CONFIG_DEBUG})
set(CMAKE_MAP_IMPORTED_CONFIG_DEBUG RELEASE)

find_package(Qt6 6.5.3 CONFIG EXACT COMPONENTS Core Gui Widgets)

set(CMAKE_MAP_IMPORTED_CONFIG_DEBUG ${temp_map_imported})
unset(temp_map_imported)

if (NOT Qt6_FOUND)
	message(FATAL_ERROR "Qt 6.5.3 is not found. Install it and pass "
	"-DCMAKE_PREFIX_PATH=<path-to-Qt>/6.5.3/<msvc2019_64 or gcc_64> or set the "
	"UNIGINE_QTROOT environment variable.")
endif()

##==============================================================================
## Target.
##==============================================================================
# The sources are in src/, a folder per tool (road, path_placer, measure, ...), the
# code they share in common/ and core/.
set(src ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(source_dirs core common object_placer path_placer road wire measure clutter baker physics_drop collisions albedo)

add_library(${target} SHARED
	${src}/core/${target}.cpp
	${src}/core/${target}.h
	${src}/core/ArtistToolWindow.cpp
	${src}/core/ArtistToolWindow.h
	${src}/core/ClusterPaintPresets.cpp
	${src}/core/ClusterPaintPresets.h
	${src}/core/ClusterPaintView.cpp
	${src}/core/ClusterPaintBrush.cpp
	${src}/core/ClusterPaintBrush.h
	${src}/core/ClusterPaintView.h
	${src}/core/Localization.cpp
	${src}/core/Localization.h
	${src}/core/ShapeDiagram.cpp
	${src}/core/ShapeDiagram.h
	${src}/core/ArtistStyle.cpp
	${src}/core/ArtistStyle.h
	${src}/core/UiHelpers.cpp
	${src}/core/UiHelpers.h
	${src}/core/UndoActions.cpp
	${src}/core/UndoActions.h
	${src}/common/AssetField.cpp
	${src}/common/AssetField.h
	${src}/common/ClusterInstances.cpp
	${src}/common/ClusterInstances.h
	${src}/common/GeneratedFiles.cpp
	${src}/common/GeneratedFiles.h
	${src}/common/NodeData.cpp
	${src}/common/NodeData.h
	${src}/baker/BakeCore.cpp
	${src}/baker/BakeCore.h
	${src}/baker/BakeOutput.cpp
	${src}/baker/BakeOutput.h
	${src}/baker/BakeGpu.cpp
	${src}/baker/BakeGpu.h
	${src}/baker/BakerWindow.cpp
	${src}/baker/BakerWindow.h
	${src}/common/AssetBrowserJump.cpp
	${src}/common/AssetBrowserJump.h
	${src}/common/AssetLocator.cpp
	${src}/common/AssetLocator.h
	${src}/common/CurveEditor.cpp
	${src}/common/CurveEditor.h
	${src}/common/CurveParent.cpp
	${src}/common/CurveParent.h
	${src}/common/Loupe.cpp
	${src}/common/Loupe.h
	${src}/common/PlaceableAsset.cpp
	${src}/common/PlaceableAsset.h
	${src}/common/SurfaceFilterButton.cpp
	${src}/common/SurfaceFilterButton.h
	${src}/common/VertexSnap.cpp
	${src}/common/VertexSnap.h
	${src}/common/ViewportPicking.cpp
	${src}/common/ViewportPicking.h
	${src}/object_placer/ObjectPlacer.cpp
	${src}/object_placer/ObjectPlacer.h
	${src}/object_placer/ObjectPlacerPage.cpp
	${src}/object_placer/ObjectPlacerPage.h
	${src}/path_placer/PathPlacer.cpp
	${src}/path_placer/PathPlacer.h
	${src}/path_placer/PathPlacerPage.cpp
	${src}/path_placer/PathPlacerPage.h
	${src}/road/MeshBender.cpp
	${src}/road/MeshBender.h
	${src}/road/RoadMask.cpp
	${src}/road/RoadLayer.cpp
	${src}/road/RoadLayer.h
	${src}/road/RoadTerrain.cpp
	${src}/road/RoadTerrain.h
	${src}/road/RoadSurfaceEditor.cpp
	${src}/road/RoadSurfaceEditor.h
	${src}/road/RoadCutout.cpp
	${src}/road/RoadCutout.h
	${src}/road/RoadBuilder.cpp
	${src}/road/RoadBuilderTerrain.cpp
	${src}/road/RoadBuilderBend.cpp
	${src}/road/RoadBuilderGenerate.cpp
	${src}/road/RoadBuilderData.h
	${src}/common/PreviewVisibility.h
	${src}/road/RoadBuilder.h
	${src}/road/RoadBuilderPage.cpp
	${src}/road/RoadViewport.cpp
	${src}/road/RoadBuilderPage.h
	${src}/road/RoadPresets.cpp
	${src}/road/RoadPresets.h
	${src}/wire/WireBuilder.cpp
	${src}/wire/WireLayout.cpp
	${src}/wire/WireBuilder.h
	${src}/wire/WireBuilderPage.cpp
	${src}/wire/WireBuilderPage.h
	${src}/wire/WireShape.cpp
	${src}/wire/WireShape.h
	${src}/measure/MeasurePage.cpp
	${src}/measure/MeasurePage.h
	${src}/measure/MeasureTool.cpp
	${src}/measure/MeasureTool.h
	${src}/clutter/ClutterUnpacker.cpp
	${src}/clutter/ClutterUnpacker.h
	${src}/clutter/ClutterUnpackPage.cpp
	${src}/clutter/ClutterUnpackPage.h
	${src}/physics_drop/PhysicsBrush.cpp
	${src}/physics_drop/PhysicsBrush.h
	${src}/physics_drop/PhysicsDrop.cpp
	${src}/physics_drop/PhysicsDrop.h
	${src}/physics_drop/PhysicsDropPage.cpp
	${src}/physics_drop/PhysicsDropPage.h
	${src}/physics_drop/PhysicsGlow.cpp
	${src}/physics_drop/PhysicsGlow.h
	${src}/physics_drop/PhysicsShapeFit.cpp
	${src}/physics_drop/PhysicsShapeFit.h
	${src}/physics_drop/PhysicsVisibility.cpp
	${src}/physics_drop/PhysicsVisibility.h
	${src}/collisions/CollisionShapes.cpp
	${src}/collisions/CollisionShapes.h
	${src}/collisions/CollisionsPage.cpp
	${src}/collisions/CollisionsPage.h
	${src}/collisions/ShapeScale.cpp
	${src}/collisions/ShapeScale.h
	${src}/albedo/AlbedoData.cpp
	${src}/albedo/AlbedoData.h
	${src}/albedo/AlbedoOptions.cpp
	${src}/albedo/AlbedoOptions.h
	${src}/albedo/ColorMeasurePage.cpp
	${src}/albedo/ColorMeasurePage.h
	${src}/albedo/PbrValidatorPage.cpp
	${src}/albedo/PbrValidatorPage.h
	${src}/albedo/AlbedoPicker.cpp
	${src}/albedo/AlbedoPicker.h
	${src}/albedo/AlbedoScan.cpp
	${src}/albedo/AlbedoScan.h
	)

if (ARTIST_TOOL_DEV_PAGES)
	list(APPEND source_dirs dev)
	set(regression ${CMAKE_CURRENT_SOURCE_DIR}/tests/regression/native)
	file(GLOB regression_includes CONFIGURE_DEPENDS "${regression}/*.inl")
	target_include_directories(${target} PRIVATE ${regression})
	set_source_files_properties(${regression}/Regression.cpp PROPERTIES
		COMPILE_DEFINITIONS "ARTIST_REGRESSION_FILE=\"$<TARGET_FILE_NAME:${target}>\"")
	target_sources(${target} PRIVATE
		${regression}/Regression.cpp
		${regression}/EditorTests.cpp
		${regression_includes}
		${regression}/Regression.h
		${regression}/RoadTests.cpp
		${regression}/ToolTests.cpp
		${regression}/PhysicsTests.cpp
		${regression}/DropTests.cpp
		${regression}/PanelTests.cpp
		${regression}/AssetTests.cpp
		${regression}/SettingsTests.cpp
		${src}/dev/ReloadPolicy.h
		${src}/dev/IconBrowserPage.cpp
		${src}/dev/IconBrowserPage.h
		${src}/dev/UiGalleryPage.cpp
		${src}/dev/UiGalleryPage.h
		)
endif()

# Every folder is searched for includes: the files include one another by name alone.
list(TRANSFORM source_dirs PREPEND ${src}/)

if(UNIX)
	set_target_properties(${target} PROPERTIES
		C_VISIBILITY_PRESET hidden
		CXX_VISIBILITY_PRESET hidden
	)
endif()

set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

target_include_directories(${target} SYSTEM
	PRIVATE
	${UNIGINE_INCLUDE_DIR}
	${source_dirs}
	)

target_link_libraries(${target}
	PRIVATE
	Unigine::Engine
	Unigine::Editor
	Qt6::Core
	Qt6::Gui
	Qt6::Widgets
	)

##==============================================================================
## Target compiling options and properties.
##==============================================================================
target_compile_definitions(${target}
	PRIVATE
	$<$<BOOL:${UNIX}>:_LINUX>
	$<$<BOOL:${UNIGINE_DOUBLE}>:UNIGINE_DOUBLE>
	$<$<BOOL:${ARTIST_TOOL_DEV_PAGES}>:ARTIST_TOOL_DEV_PAGES>
	QT_NO_DEBUG
	## windows.h (the free memory the baker may take): without these its min/max
	## macros and its huge include set break Qt and std headers
	$<$<NOT:$<BOOL:${UNIX}>>:NOMINMAX>
	$<$<NOT:$<BOOL:${UNIX}>>:WIN32_LEAN_AND_MEAN>
	)

## the plugin manifest is embedded by moc: reconfigure when it changes
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/artist_tool.json")

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
	set(UNIGINE_COMPILER_IS_MSVC TRUE)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
	set(UNIGINE_COMPILER_IS_CLANG TRUE)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
	set(UNIGINE_COMPILER_IS_GNU TRUE)
endif()

# Ninja matches /showIncludes byte-for-byte. On localized MSVC, CMake can
# decode the compiler's prefix in the wrong code page and silently record
# zero dependencies. Probe the raw bytes in the build environment instead.
if(UNIGINE_COMPILER_IS_MSVC AND CMAKE_GENERATOR MATCHES "^Ninja")
	set(probe_dir "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/artist_tool_probe")
	file(MAKE_DIRECTORY "${probe_dir}")
	file(WRITE "${probe_dir}/probe.h" "")
	file(WRITE "${probe_dir}/probe.cpp" "#include \"probe.h\"\n")
	execute_process(COMMAND "${CMAKE_CXX_COMPILER}" /nologo /showIncludes /Zs probe.cpp
		WORKING_DIRECTORY "${probe_dir}" OUTPUT_VARIABLE includes ERROR_VARIABLE includes
		RESULT_VARIABLE status ENCODING NONE)
	if(status EQUAL 0 AND includes MATCHES "([^\r\n]+: +)[A-Za-z]:[/\\\\][^\r\n]*probe.h")
		set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_1}")
	else()
		message(FATAL_ERROR "Cannot detect MSVC /showIncludes prefix: ${includes}")
	endif()
endif()

if (UNIGINE_COMPILER_IS_MSVC)
	target_compile_definitions(${target}
		PRIVATE
		_CRT_SECURE_NO_DEPRECATE
	)
	include(ProcessorCount)
	ProcessorCount(proc_count)
	target_compile_options(${target}
		PRIVATE
		/FS				# Forces writes to the program database (PDB) file to be serialized through MSPDBSRV.EXE.
		/fp:fast		# Specifies floating-point behavior.
		/bigobj			# Increases the number of addressable sections in an .obj file.
		/EHsc			# Specifies the kind of exception handling used by the compiler.
		/MP${proc_count}	# Build with Multiple Processes.
		/utf-8			# Source files are UTF-8 encoded (Russian UI strings).
		/Zi				# Debug info in all configs (store requirement: PDBs for release too).
		/FI${src}/msvc_stdext_shim.h	# Qt 6.5.3 vs new MSVC STL (stdext removed).
	)
	unset(proc_count)
	target_link_options(${target} PRIVATE "/DEBUG" "/INCREMENTAL:NO")
	target_link_options(${target} INTERFACE "/FIXED:NO")

elseif(UNIGINE_COMPILER_IS_GNU OR UNIGINE_COMPILER_IS_CLANG)

	target_compile_options(${target}
		PRIVATE
		-m64
		-msse4.2
		-ffast-math
		-fno-finite-math-only	# NaN and infinity checks (std::isnan, std::isfinite) stay.
		-fno-strict-aliasing
		$<$<NOT:$<CONFIG:Debug>>:-fomit-frame-pointer>
	)
endif ()

# Debug and RelWithDebInfo both produce the d-suffixed binary linked against
# the d-suffixed engine/editor libraries (see Find*.cmake); the store expects
# "debug" plugin binaries to be optimized builds with debug info.
set_target_properties(${target}
	PROPERTIES
	OUTPUT_NAME ${binary_name}$<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:d>
	LIBRARY_OUTPUT_DIRECTORY_RELEASE ${OUTPUT_PLUGIN_DIR}
	LIBRARY_OUTPUT_DIRECTORY_DEBUG ${OUTPUT_PLUGIN_DIR}
	LIBRARY_OUTPUT_DIRECTORY_RELWITHDEBINFO ${OUTPUT_PLUGIN_DIR}
	RUNTIME_OUTPUT_DIRECTORY_RELEASE ${OUTPUT_PLUGIN_DIR}
	RUNTIME_OUTPUT_DIRECTORY_DEBUG ${OUTPUT_PLUGIN_DIR}
	RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${OUTPUT_PLUGIN_DIR}
	PDB_OUTPUT_DIRECTORY_RELEASE ${OUTPUT_PLUGIN_DIR}
	PDB_OUTPUT_DIRECTORY_RELWITHDEBINFO ${OUTPUT_PLUGIN_DIR}
	CXX_VISIBILITY_PRESET hidden
	)

# Kept in the CMake build directory, outside the installed plugin and the project data.
# A Dev-only source-list edit also changes the shared CMake hash. Regenerate
# both link stamps even if Ninja has no object to recompile in Release.
file(GLOB artist_build_scripts "${CMAKE_CURRENT_SOURCE_DIR}/cmake/*.cmake")
set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt" "${CMAKE_CURRENT_SOURCE_DIR}/artist_tool.json"
	"${CMAKE_CURRENT_SOURCE_DIR}/src/dev/ReloadPolicy.h" ${artist_build_scripts})
add_custom_command(TARGET ${target} POST_BUILD
	COMMAND "${CMAKE_COMMAND}"
		"-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
		"-DBINARY=$<TARGET_FILE:${target}>"
		"-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/artist-tool-$<CONFIG>.json"
		"-DDEV=$<BOOL:${ARTIST_TOOL_DEV_PAGES}>"
		"-DDOUBLE=$<BOOL:${UNIGINE_DOUBLE}>"
		"-DSDK=${UNIGINE_SDK_PATH}"
		-P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/RegressionStamp.cmake"
	VERBATIM)
