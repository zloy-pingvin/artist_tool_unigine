#pragma once

#include "AlbedoData.h"

#include <QWidget>

#include <functional>
#include <map>
#include <memory>

class QToolButton;

namespace ArtistTool
{

// The settings the Color Measure and PBR Validator pages share: the rules (tolerant or
// strict) and whether water and wet surfaces are skipped. A change on one page shows on
// the other. Kept in the settings of the plugin.
class AlbedoOptions
{
public:
	AlbedoOptions();

	bool strict() const { return strict_; }
	void setStrict(bool strict);
	bool skipWet() const { return skip_wet_; }
	void setSkipWet(bool skip);
	Albedo::Limits limits() const { return Albedo::limits(strict_); }

	// Back to the defaults (Reset All Plugin Settings).
	void reset();

	// Called after every change. The id takes the listener off again.
	int listen(const std::function<void()> &listener);
	void unlisten(int id);

private:
	void changed();

	bool strict_{false};
	bool skip_wet_{true};
	int next_id_{1};
	std::map<int, std::function<void()>> listeners_;
};

// The two buttons of the rules, Tolerant 30-240 and Strict 50-240, bound to the options.
class AlbedoRulesButtons final : public QWidget
{
public:
	explicit AlbedoRulesButtons(const std::shared_ptr<AlbedoOptions> &options, QWidget *parent = nullptr);
	~AlbedoRulesButtons() override;

	// To be given the size of the other buttons of the page.
	QList<QToolButton *> buttons() const { return {tolerant_, strict_}; }

private:
	std::shared_ptr<AlbedoOptions> options_;
	int listener_{0};
	QToolButton *tolerant_{nullptr};
	QToolButton *strict_{nullptr};
};

} // namespace ArtistTool
