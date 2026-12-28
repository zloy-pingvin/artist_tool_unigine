#pragma once

#include "CollisionShapes.h"
#include "Localization.h"
#include "PlaceableAsset.h"

#include <UnigineEvent.h>
#include <UnigineGUID.h>
#include <UnigineVector.h>

#include <QVector>
#include <QWidget>

class QButtonGroup;
class QLabel;
class QPushButton;
class QSlider;
class QSpinBox;
class QToolButton;

namespace ArtistTool
{

class AssetField;

// "Collisions" tool page, one mode at a time:
//  - Clusters: shapes for every copy of a Mesh Cluster or a Mesh Clutter, from a .node file;
//  - Normalize: a copy of a node with its scale put into the sizes of the shapes;
//  - Blocks: shapes for a level built of blocks, by the names of the surfaces;
//  - Split / Unite: the shapes of all the clusters of the world by the cells of a grid.
class CollisionsPage final : public QWidget
{
public:
	explicit CollisionsPage(QWidget *parent = nullptr);
	~CollisionsPage() override;

	// Puts the controls of the page back to their defaults and forgets the remembered ones.
	void resetSettings();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	enum PageMode
	{
		MODE_COPIES = 0,
		MODE_NORMALIZE,
		MODE_BLOCKS,
		MODE_SPLIT,
	};

	void build_ui();
	QWidget *build_mode_row();
	QWidget *build_copies_group();
	QWidget *build_normalize_group();
	QWidget *build_blocks_group();
	QWidget *build_split_group();
	// A number field with a slider tied to it, the wheel left to the page.
	QSlider *make_slider(QSpinBox *&box, int minimum, int maximum, const QString &tooltip);

	void load_settings();
	void save_settings() const;
	void create_shortcuts();
	void update_shortcuts_active();

	void apply_mode();
	void refresh();
	void show_report(const CollisionReport &report);
	void take_shapes_asset(const Unigine::Vector<Unigine::UGUID> &guids);
	void show_shapes_asset();

	// The hotkeys press the button of the mode, which does nothing while it is gray.
	void press_create();
	void press_remove();

	Localization loc_;
	Unigine::EventConnections connections_;
	PlaceableAsset shapes_asset_;

	QButtonGroup *mode_{nullptr};
	QLabel *description_{nullptr};
	QVector<QWidget *> mode_groups_;

	QLabel *copies_label_{nullptr};
	AssetField *shapes_field_{nullptr};
	QPushButton *copies_create_{nullptr};
	QPushButton *copies_remove_{nullptr};

	QLabel *normalize_label_{nullptr};
	QPushButton *normalize_create_{nullptr};
	QPushButton *normalize_refresh_{nullptr};
	QPushButton *normalize_remove_{nullptr};

	QLabel *blocks_label_{nullptr};
	QSpinBox *blocks_steps_{nullptr};
	QPushButton *blocks_create_{nullptr};
	QPushButton *blocks_remove_{nullptr};

	QSpinBox *split_step_{nullptr};
	QPushButton *split_button_{nullptr};
	QPushButton *unite_button_{nullptr};

	QLabel *status_label_{nullptr};
	QToolButton *hotkeys_header_{nullptr};
	QLabel *hotkeys_{nullptr};
};

} // namespace ArtistTool
