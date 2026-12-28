#include "AlbedoOptions.h"

#include "Localization.h"
#include "UiHelpers.h"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QSettings>
#include <QToolButton>

namespace ArtistTool
{

namespace
{

QSettings settings()
{
	return QSettings(QString::fromUtf8("zloy_pingvin"), QString::fromUtf8("artist_tool"));
}

} // namespace

AlbedoOptions::AlbedoOptions()
{
	QSettings s = settings();
	strict_ = s.value("albedo/strict", false).toBool();
	skip_wet_ = s.value("albedo/skip_wet", true).toBool();
}

void AlbedoOptions::setStrict(bool strict)
{
	if (strict_ == strict)
		return;
	strict_ = strict;
	QSettings s = settings();
	s.setValue("albedo/strict", strict);
	changed();
}

void AlbedoOptions::setSkipWet(bool skip)
{
	if (skip_wet_ == skip)
		return;
	skip_wet_ = skip;
	QSettings s = settings();
	s.setValue("albedo/skip_wet", skip);
	changed();
}

void AlbedoOptions::reset()
{
	setStrict(false);
	setSkipWet(true);
}

int AlbedoOptions::listen(const std::function<void()> &listener)
{
	const int id = next_id_++;
	listeners_[id] = listener;
	return id;
}

void AlbedoOptions::unlisten(int id)
{
	listeners_.erase(id);
}

void AlbedoOptions::changed()
{
	// A copy: a listener may take itself off.
	const std::map<int, std::function<void()>> listeners = listeners_;
	for (const auto &it : listeners)
		it.second();
}

AlbedoRulesButtons::AlbedoRulesButtons(const std::shared_ptr<AlbedoOptions> &options, QWidget *parent)
	: QWidget(parent)
	, options_(options)
{
	const Localization loc;
	const auto make = [](const QString &text, const QString &tooltip) {
		QToolButton *button = new QToolButton;
		button->setText(text);
		button->setCheckable(true);
		button->setFocusPolicy(Qt::NoFocus);
		button->setToolTip(tooltip);
		button->setProperty("artistChoice", true);
		return button;
	};
	tolerant_ = make(uiText("Tolerant 30-240", "Мягко 30-240"),
		loc.tip("Substance PBR Guide, tolerant range: non-metals 30-240, metals from 180.",
			"Substance PBR Guide, мягкий диапазон: неметаллы 30-240, металлы от 180."));
	strict_ = make(uiText("Strict 50-240", "Строго 50-240"),
		loc.tip("Substance PBR Guide, strict range: non-metals 50-240, metals from 180.",
			"Substance PBR Guide, строгий диапазон: неметаллы 50-240, металлы от 180."));
	QButtonGroup *group = new QButtonGroup(this);
	group->addButton(tolerant_);
	group->addButton(strict_);
	(options_->strict() ? strict_ : tolerant_)->setChecked(true);
	connect(strict_, &QToolButton::toggled, this, [this](bool on) { options_->setStrict(on); });

	QHBoxLayout *layout = new QHBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(3);
	layout->addWidget(tolerant_);
	layout->addWidget(strict_);

	// The other page changed the rules.
	listener_ = options_->listen([this]() {
		QToolButton *button = options_->strict() ? strict_ : tolerant_;
		if (!button->isChecked())
		{
			const QSignalBlocker block(strict_);
			button->setChecked(true);
		}
	});
}

AlbedoRulesButtons::~AlbedoRulesButtons()
{
	options_->unlisten(listener_);
}

} // namespace ArtistTool
