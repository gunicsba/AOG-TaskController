#include "ui_status.hpp"

#include "AOG_TC.iop.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace
{
	constexpr std::int32_t XTE_NO_LINE = 3'200'000;
	constexpr std::int32_t XTE_AUTOSTEER_OFF = 3'202'000;

	std::string no_data_text(std::uint32_t silentMs)
	{
		const std::uint32_t seconds = silentMs / 1000;
		return "No data for " + (seconds > 99 ? std::string("99+") : std::to_string(seconds)) + " s";
	}

	std::string guidance_text(std::int32_t raw)
	{
		const std::int32_t cm = std::abs(static_cast<std::int64_t>(raw)) / 1000;
		if (0 == cm)
		{
			return "On the line";
		}
		return std::to_string(cm) + " cm " + (raw > 0 ? "left" : "right") + " of line";
	}

	std::string mismatch_problem(const std::vector<SectionView> &sections, bool developerMode)
	{
		std::optional<SectionView> kind;
		std::vector<std::size_t> numbers;
		for (std::size_t i = 0; i < sections.size() && i < MAX_UI_SECTIONS; ++i)
		{
			if (SectionView::ShouldBeOn != sections[i] && SectionView::ShouldBeOff != sections[i])
			{
				continue;
			}
			kind = kind.value_or(sections[i]);
			if (*kind == sections[i])
			{
				numbers.push_back(i + 1);
			}
		}

		const bool shouldBeOn = SectionView::ShouldBeOn == kind;
		std::string line1;
		if (1 == numbers.size())
		{
			line1 = "Section " + std::to_string(numbers[0]) + (shouldBeOn ? " reports off, but" : " reports on, but");
		}
		else if (2 == numbers.size())
		{
			line1 = "Sections " + std::to_string(numbers[0]) + ", " + std::to_string(numbers[1]) + (shouldBeOn ? " report off, but" : " report on, but");
		}
		else
		{
			line1 = std::to_string(numbers.size()) + (shouldBeOn ? " sections report off, but" : " sections report on, but");
		}
		const std::string target = std::string(1 == numbers.size() ? "it" : "them") + (shouldBeOn ? " on" : " off");
		if (developerMode)
		{
			return line1 + "\nthe task controller asks for\n" + target + ". Check the implement's\nsection switches.\nSee the Devices page.";
		}
		return line1 + "\nAgOpenGPS asks for " + target + ". Check\nthe implement's section switches.\nSee the Devices page.";
	}
} // namespace

UiStatus compute_ui_status(const UiInputs &in)
{
	UiStatus out;
	const bool connected = in.aogSilentMs && *in.aogSilentMs < AOG_CONNECTED_MS;
	const bool lost = in.aogSilentMs && !connected;
	const bool ignored = !connected && !in.aogIgnoredSender.empty();
	// Developer mode ignores AOG, so losing it is no fault
	const bool lostAlarm = !in.developerMode && lost;

	std::size_t mismatched = 0;
	std::optional<std::size_t> firstMismatch;
	std::size_t reportedOn = 0;
	for (std::size_t i = 0; i < in.sections.size() && i < MAX_UI_SECTIONS; ++i)
	{
		const SectionView view = in.sections[i];
		if (SectionView::ShouldBeOn == view || SectionView::ShouldBeOff == view)
		{
			++mismatched;
			firstMismatch = firstMismatch.value_or(i);
		}
		if (SectionView::On == view || SectionView::ShouldBeOff == view || SectionView::Manual == view)
		{
			++reportedOn;
		}
	}
	reportedOn += in.reportedOnBeyondBars;
	out.sectionsReportedOn = static_cast<std::uint8_t>(reportedOn);
	out.alarm = lostAlarm && in.sectionControlOn && reportedOn > 0;

	if (connected)
	{
		out.aog = { "Connected", UiColour::Green };
	}
	else if (ignored)
	{
		out.aog = { "Wrong subnet", UiColour::Red };
	}
	else if (lost)
	{
		out.aog = { no_data_text(*in.aogSilentMs), UiColour::Red };
	}
	else
	{
		out.aog = { "No data yet", UiColour::Grey };
	}

	if (in.implementPresent)
	{
		std::string name = to_latin1(in.implementName);
		out.implement = { name.empty() ? "Implement" : std::move(name), UiColour::Green };
	}
	else
	{
		out.implement = { "None connected", UiColour::Grey };
	}

	if (!in.implementPresent)
	{
		out.sectionControl = { "None connected", UiColour::Grey };
	}
	else if (0 == in.sectionCount)
	{
		out.sectionControl = { "No sections", UiColour::Grey };
	}
	else if (mismatched > 0)
	{
		out.sectionControl = { 1 == mismatched ? "Section " + std::to_string(*firstMismatch + 1) + " not following" : std::to_string(mismatched) + " sections not following", UiColour::Red };
	}
	else if (!in.sectionControlOn)
	{
		out.sectionControl = { "Off", UiColour::Grey };
	}
	else if (in.developerMode)
	{
		out.sectionControl = { "On", UiColour::Green };
	}
	else if (!connected && reportedOn > 0)
	{
		out.sectionControl = { "On, last state held", UiColour::Amber };
	}
	else if (!connected)
	{
		out.sectionControl = { "On, waiting for AgOpenGPS", UiColour::Grey };
	}
	else if (!in.sectionDemandArriving)
	{
		out.sectionControl = { "On, waiting for a field", UiColour::Grey };
	}
	else
	{
		out.sectionControl = { "On", UiColour::Green };
	}

	if (!connected)
	{
		out.field = { "Unknown", UiColour::Grey };
	}
	else if (!in.fieldName.empty())
	{
		out.field = { to_latin1(in.fieldName), UiColour::Green };
	}
	else if (in.sectionDemandArriving && !in.aogSendsFieldName)
	{
		out.field = { "Open", UiColour::Green };
	}
	else
	{
		out.field = { "None open", UiColour::Grey };
	}

	if (!connected || !in.xteRaw)
	{
		out.guidance = { "Unknown", UiColour::Grey };
	}
	else if (XTE_NO_LINE == *in.xteRaw)
	{
		out.guidance = { "No guidance line", UiColour::Grey };
	}
	else if (XTE_AUTOSTEER_OFF == *in.xteRaw)
	{
		out.guidance = { "Autosteer off", UiColour::Grey };
	}
	else
	{
		out.guidance = { guidance_text(*in.xteRaw), UiColour::Green };
	}

	if (!in.implementPresent)
	{
		out.sectionsOn = { "None connected", UiColour::Grey };
	}
	else
	{
		out.sectionsOn.text = std::to_string(reportedOn) + " of " + std::to_string(in.sectionCount);
		out.sectionsOn.colour = mismatched > 0 ? UiColour::Red : (reportedOn > 0 ? UiColour::Green : UiColour::Grey);
	}

	const bool anyRed = (!in.developerMode && UiColour::Red == out.aog.colour) || UiColour::Red == out.sectionControl.colour || UiColour::Red == out.sectionsOn.colour;
	const bool fault = anyRed || in.workingWithoutDemand || !in.tcAddressOk || in.tecuClaimFailed;
	if (in.developerMode)
	{
		// Named even on a fault: on a 16-colour VT the navy bar can look like the normal dark one
		out.header = { "Developer", fault ? UiColour::Red : UiColour::Amber };
	}
	else if (fault)
	{
		out.header = { "Problem", UiColour::Red };
	}
	else if (in.sectionControlOn && connected && reportedOn > 0)
	{
		out.header = { "Working", UiColour::Green };
	}
	else if (connected && in.implementPresent)
	{
		out.header = { "Ready", UiColour::Green };
	}
	else
	{
		out.header = { "Waiting", UiColour::Grey };
	}

	if (!in.tcAddressOk)
	{
		out.problem = "This task controller could not\nclaim address 247. Another device\nmay use it.\nSee the Devices page.";
	}
	else if (lostAlarm && reportedOn > 0)
	{
		out.problem = "AgOpenGPS stopped sending.\nImplement reports " + std::to_string(reportedOn) + (1 == reportedOn ? " section on." : " sections on.") + "\nCheck AgIO and the cable.";
	}
	else if (mismatched > 0)
	{
		out.problem = mismatch_problem(in.sections, in.developerMode);
	}
	else if (in.workingWithoutDemand)
	{
		out.problem = "The implement is working, but\nAgOpenGPS asks for no sections.\nIs section Auto on in AgOpenGPS?";
	}
	else if (!in.developerMode && ignored)
	{
		out.problem = "AgOpenGPS is on another subnet.\nSent from: " + in.aogIgnoredSender + "\nListening on: " + in.aogSubnet + ".x\nSet the subnet in AgIO.";
	}
	else if (lostAlarm && !in.pcOnAogSubnet)
	{
		out.problem = in.pcAddress.empty() ? "AgOpenGPS stopped sending.\nThis PC has no network address.\nCheck the cable and the subnet\nin AgIO." : "AgOpenGPS stopped sending.\nThis PC is " + in.pcAddress + ", not\non " + in.aogSubnet + ".x. Check the\ncable and the subnet in AgIO.";
	}
	else if (lostAlarm)
	{
		out.problem = "AgOpenGPS stopped sending.\nCheck AgIO and the network cable.";
	}
	else if (in.tecuClaimFailed)
	{
		out.problem = "The Tractor ECU could not claim\naddress 240. Implements get no\nspeed from this task controller.\nSee the Devices page.";
	}

	if (out.problem.empty())
	{
		if (in.developerMode && in.implementPresent && !in.sectionControlOn)
		{
			out.homeHint = "Developer mode: section control is off,\nthe implement's own switches decide.";
		}
		else if (in.developerMode && in.implementPresent && !in.anySectionAsked)
		{
			out.homeHint = "Developer mode: the task controller asks\nfor no sections. Tap one on the Sections page.";
		}
		else if (in.developerMode)
		{
			out.homeHint = "Developer mode: AgOpenGPS sections\nand speed are ignored.";
			out.sectionsHint = "Developer mode: tap a section to switch it.";
		}
		else if (!connected)
		{
			if (in.pcOnAogSubnet)
			{
				out.homeHint = "Waiting for AgOpenGPS on " + in.aogSubnet + ".x.\nCheck that AgIO is running.";
			}
			else
			{
				out.homeHint = in.pcAddress.empty() ? "This PC has no network address.\nCheck the network cable and the subnet in AgIO." : "This PC is " + in.pcAddress + ", not on " + in.aogSubnet + ".x.\nCheck the network cable and the subnet in AgIO.";
			}
		}
		else if (!in.implementPresent)
		{
			out.homeHint = "Waiting for an implement to connect.";
		}
		else if (!in.sectionControlOn)
		{
			out.homeHint = "Section control is off: the implement's own\nswitches decide. Turn it on in AgOpenGPS.";
		}
		else if (!in.sectionDemandArriving)
		{
			out.homeHint = "Open a field in AgOpenGPS to start.";
		}
		else if (!in.anySectionAsked && 0 == reportedOn)
		{
			out.homeHint = "Sections are off: AgOpenGPS asks for none\n(slow, reversing or already covered).";
		}
		else
		{
			out.homeHint = "Sections follow AgOpenGPS.";
			out.sectionsHint = "Filled is on, empty is off, as the implement reports.";
		}
		if (out.sectionsHint.empty())
		{
			out.sectionsHint = out.homeHint;
		}
	}
	return out;
}

std::vector<SectionView> SectionMismatchTracker::update(const std::vector<bool> &setpointOn, const std::vector<bool> &actualOn, bool checking, std::uint32_t nowMs, bool sectionControlOn)
{
	std::vector<SectionView> views(actualOn.size());
	if (!checking)
	{
		pairs_.clear();
		for (std::size_t i = 0; i < actualOn.size(); ++i)
		{
			views[i] = actualOn[i] ? (sectionControlOn ? SectionView::On : SectionView::Manual) : SectionView::Off;
		}
		return views;
	}

	pairs_.resize(actualOn.size(), Pair{ false, false, nowMs });
	for (std::size_t i = 0; i < actualOn.size(); ++i)
	{
		const bool setpoint = i < setpointOn.size() && setpointOn[i];
		const bool actual = actualOn[i];
		Pair &pair = pairs_[i];
		if (pair.setpoint != setpoint || pair.actual != actual)
		{
			pair = { setpoint, actual, nowMs };
		}
		const bool held = nowMs - pair.sinceMs >= HOLD_MS;
		if (setpoint == actual)
		{
			views[i] = actual ? SectionView::On : SectionView::Off;
		}
		else if (setpoint)
		{
			views[i] = held ? SectionView::ShouldBeOn : SectionView::Off;
		}
		else
		{
			views[i] = held ? SectionView::ShouldBeOff : SectionView::On;
		}
	}
	return views;
}

BoomRowsLayout layout_boom_rows(const std::vector<BoomInput> &booms, const std::vector<CellGeometry> &geometry, std::uint16_t barWidth, std::uint16_t areaHeight)
{
	BoomRowsLayout layout;
	const std::size_t rows = (std::min)(booms.size(), MAX_BOOM_ROWS);
	if (0 == rows)
	{
		return layout;
	}
	const auto pitch = static_cast<std::uint16_t>((std::min)(30, areaHeight / static_cast<int>(rows)));
	layout.height = static_cast<std::uint16_t>(pitch > 8 ? pitch - 6 : pitch);

	// To scale when every shown section has an offset and a width
	std::int64_t left = 0;
	std::int64_t right = 0;
	bool toScale = true;
	bool first = true;
	for (std::size_t row = 0; row < rows && toScale; ++row)
	{
		for (std::size_t i = booms[row].firstSection; i < static_cast<std::size_t>(booms[row].firstSection) + booms[row].count; ++i)
		{
			if (i >= geometry.size() || !geometry[i].yOffset_mm || !geometry[i].width_mm || *geometry[i].width_mm <= 0)
			{
				toScale = false;
				break;
			}
			const std::int64_t l = static_cast<std::int64_t>(*geometry[i].yOffset_mm) * 2 - *geometry[i].width_mm;
			const std::int64_t r = static_cast<std::int64_t>(*geometry[i].yOffset_mm) * 2 + *geometry[i].width_mm;
			left = first ? l : (std::min)(left, l);
			right = first ? r : (std::max)(right, r);
			first = false;
		}
	}
	toScale = toScale && !first && right > left;
	layout.toScale = toScale;

	for (std::size_t row = 0; row + 1 < rows; ++row)
	{
		const auto &a = booms[row].xOffset_mm;
		const auto &b = booms[row + 1].xOffset_mm;
		// Booms in the same place (dispensers over one strip) have no gap to show
		layout.gaps.push_back((a && b && *a != *b) ? format_metres(std::abs(*a - *b)) : "");
	}
	for (std::size_t row = 0; row < rows; ++row)
	{
		const auto &boom = booms[row];
		layout.labels.push_back(boom.label);
		const auto y = static_cast<std::int16_t>(row * pitch);
		layout.rowY.push_back(y);
		for (std::uint8_t n = 0; n < boom.count && layout.cells.size() < MAX_UI_SECTIONS; ++n)
		{
			const std::size_t section = static_cast<std::size_t>(boom.firstSection) + n;
			std::int64_t x0;
			std::int64_t x1;
			if (toScale)
			{
				// Doubled millimetres keep the half widths exact
				const std::int64_t l = static_cast<std::int64_t>(*geometry[section].yOffset_mm) * 2 - *geometry[section].width_mm;
				const std::int64_t r = static_cast<std::int64_t>(*geometry[section].yOffset_mm) * 2 + *geometry[section].width_mm;
				x0 = ((l - left) * barWidth + (right - left) / 2) / (right - left);
				x1 = ((r - left) * barWidth + (right - left) / 2) / (right - left);
			}
			else
			{
				x0 = static_cast<std::int64_t>(n) * barWidth / boom.count;
				x1 = static_cast<std::int64_t>(n + 1) * barWidth / boom.count;
			}
			const std::int64_t gap = boom.count > 16 ? 1 : 3;
			BoomCell cell;
			cell.section = static_cast<std::uint8_t>(section);
			cell.x = static_cast<std::int16_t>(x0 + (gap > 1 ? 1 : 0));
			cell.y = y;
			cell.width = static_cast<std::uint16_t>((std::max)(x1 - x0 - gap, static_cast<std::int64_t>(2)));
			layout.cells.push_back(cell);
		}
	}
	return layout;
}

MountKind mount_kind(std::optional<std::int32_t> connectorType, std::optional<std::int32_t> hitchToBoomMm)
{
	// DDI 157: 1 drawbar, 4 hitch hook, 5 clevis, 6 piton, 7 CUNA, 8 ball, 10 pivot wagon hitch are towed;
	// 2 and 3 are the three-point hitch, 0 unknown, 9 self-propelled
	if (connectorType)
	{
		switch (*connectorType)
		{
			case 1:
			case 4:
			case 5:
			case 6:
			case 7:
			case 8:
			case 10:
				return MountKind::Trailed;
			default:
				break;
		}
	}
	return (hitchToBoomMm && *hitchToBoomMm > 0) ? MountKind::Front : MountKind::Rear;
}

MountLayout layout_mount(MountKind kind, std::optional<std::int32_t> hitchToBoomMm)
{
	constexpr std::int16_t TRACTOR = 56;
	constexpr std::int16_t BOX = 36;
	constexpr std::int16_t RING = 12;
	constexpr std::int16_t GAP = 4;
	constexpr auto WIDTH = static_cast<std::int16_t>(MOUNT_DIAGRAM_WIDTH);
	const std::string distance = hitchToBoomMm ? format_metres(std::abs(*hitchToBoomMm)) : "";
	MountLayout layout;
	switch (kind)
	{
		case MountKind::Front:
			layout.boxX = 0;
			layout.tractorX = WIDTH - TRACTOR;
			layout.line1X = BOX + GAP;
			layout.line1Width = static_cast<std::uint16_t>(layout.tractorX - GAP - layout.line1X);
			layout.text1 = distance;
			break;
		case MountKind::Rear:
			layout.tractorX = 0;
			layout.boxX = WIDTH - BOX;
			layout.line1X = TRACTOR + GAP;
			layout.line1Width = static_cast<std::uint16_t>(layout.boxX - GAP - layout.line1X);
			layout.text1 = distance;
			break;
		case MountKind::Trailed:
		{
			layout.tractorX = 0;
			layout.boxX = WIDTH - BOX;
			layout.line1X = TRACTOR + GAP;
			const auto ringX = static_cast<std::int16_t>(layout.line1X + 60);
			layout.ringX = ringX;
			layout.line1Width = static_cast<std::uint16_t>(ringX - GAP - layout.line1X);
			layout.line2X = static_cast<std::int16_t>(ringX + RING + GAP);
			layout.line2Width = static_cast<std::uint16_t>(layout.boxX - GAP - layout.line2X);
			layout.text2 = distance;
			break;
		}
	}
	return layout;
}

BarLayout layout_bar(std::uint8_t sections, std::uint16_t barWidth)
{
	BarLayout layout;
	const std::uint16_t n = std::min<std::uint16_t>(sections, MAX_UI_SECTIONS);
	if (0 == n)
	{
		return layout;
	}
	layout.gap = n <= 8 ? 5 : (n <= 16 ? 4 : (n <= 32 ? 2 : 1));
	layout.width = static_cast<std::uint16_t>((barWidth - layout.gap * (n - 1)) / n);
	const int x0 = (barWidth - (n * layout.width + (n - 1) * layout.gap)) / 2;
	layout.numbersInside = layout.width >= 24;
	const int labelStep = n <= 32 ? 4 : 8;
	for (int i = 0; i < n; ++i)
	{
		layout.x.push_back(static_cast<std::int16_t>(x0 + i * (layout.width + layout.gap)));
		const int number = i + 1;
		const bool labelled = 1 == number || n == number || (0 == number % labelStep && n - number > 2);
		layout.labelBelow.push_back(!layout.numbersInside && labelled);
	}
	return layout;
}

void EventList::add(UiEvent event)
{
	rows_.push_front(std::move(event));
	if (rows_.size() > CAPACITY)
	{
		rows_.pop_back();
	}
}

void EventList::resolve(const std::string &key)
{
	for (UiEvent &event : rows_)
	{
		if (event.activeKey == key)
		{
			event.active = false;
		}
	}
}

const std::deque<UiEvent> &EventList::rows() const
{
	return rows_;
}

std::string to_latin1(std::string_view utf8)
{
	std::string out;
	std::size_t i = 0;
	const auto isContinuation = [&](std::size_t at) { return at < utf8.size() && (static_cast<unsigned char>(utf8[at]) & 0xC0) == 0x80; };
	while (i < utf8.size())
	{
		const auto lead = static_cast<unsigned char>(utf8[i]);
		if (lead < 0x80)
		{
			out += static_cast<char>(lead);
			++i;
		}
		else if (lead >= 0xC2 && lead <= 0xDF && isContinuation(i + 1))
		{
			const unsigned codePoint = ((lead & 0x1Fu) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu);
			out += codePoint <= 0xFF ? static_cast<char>(codePoint) : '?';
			i += 2;
		}
		else
		{
			const std::size_t length = lead >= 0xF0 && lead <= 0xF4 ? 4 : (lead >= 0xE0 && lead <= 0xEF ? 3 : 0);
			bool valid = length > 0;
			for (std::size_t k = 1; k < length; ++k)
			{
				valid = valid && isContinuation(i + k);
			}
			out += '?';
			i += valid ? length : 1;
		}
	}
	return out;
}

std::string shorten(std::string text, std::size_t capacity)
{
	if (text.size() > capacity)
	{
		const std::size_t dots = std::min<std::size_t>(capacity, 2);
		text.resize(capacity - dots);
		text.append(dots, '.');
	}
	return text;
}

std::string format_speed(std::int32_t mmPerS)
{
	const long long absolute = std::abs(static_cast<long long>(mmPerS));
	const long long tenths = (absolute * 36 + 500) / 1000;
	return std::string(mmPerS < 0 && tenths > 0 ? "Rev " : "") + std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " km/h";
}

namespace
{
	std::string seconds_text(std::int32_t ms)
	{
		char text[32];
		std::snprintf(text, sizeof(text), "%.2f", ms / 1000.0);
		std::string out = text;
		while (out.back() == '0')
		{
			out.pop_back();
		}
		if (out.back() == '.')
		{
			out.pop_back();
		}
		return out;
	}

	std::string range_text(const char *name, std::vector<std::int32_t> values)
	{
		if (values.empty())
		{
			return "";
		}
		const auto [low, high] = std::minmax_element(values.begin(), values.end());
		return std::string(name) + " " + seconds_text(*low) + (*low == *high ? "" : "-" + seconds_text(*high)) + " s";
	}
} // namespace

std::string turn_times_text(const std::vector<std::int32_t> &onMs, const std::vector<std::int32_t> &offMs)
{
	const std::string on = range_text("on", onMs);
	const std::string off = range_text("off", offMs);
	return on + ((on.empty() || off.empty()) ? "" : ", ") + off;
}

std::string format_metres(std::int32_t mm)
{
	const long long absolute = std::abs(static_cast<long long>(mm));
	const long long cm = (absolute + 5) / 10;
	char text[32];
	std::snprintf(text, sizeof(text), "%s%lld.%02lld m", mm < 0 && cm > 0 ? "-" : "", cm / 100, cm % 100);
	return text;
}

std::string offset_text(std::optional<std::int32_t> boomX, std::optional<std::int32_t> boomY, std::optional<std::int32_t> connectorX)
{
	if (!boomX)
	{
		return "Offset not given";
	}
	const std::int32_t x = *boomX - connectorX.value_or(0);
	const char *reference = connectorX ? "hitch" : "reference point";
	std::string text;
	if (0 == x)
	{
		text = std::string("At ") + reference;
	}
	else
	{
		text = format_metres(std::abs(x)) + (x < 0 ? " behind " : " ahead of ") + reference;
	}
	if (boomY)
	{
		text += "\n" + (0 == *boomY ? std::string("centred") : format_metres(std::abs(*boomY)) + (*boomY > 0 ? " right" : " left"));
	}
	return text;
}

const char *device_class_name(std::uint8_t deviceClass)
{
	static constexpr std::array<const char *, 28> NAMES = { "Implement", "Tractor", "Primary tillage", "Secondary tillage", "Seeder", "Spreader", "Sprayer", "Harvester", "Root harvester", "Forage harvester", "Irrigation", "Trailer", "Farmyard", "Auxiliary unit", "Special crops", "Municipal", "Skidder", "Sensor system", "Implement", "Timber harvester", "Forwarder", "Timber loader", "Timber processor", "Mulcher", "Utility vehicle", "Slurry applicator", "Feeder mixer", "Weeder" };
	return deviceClass < NAMES.size() ? NAMES[deviceClass] : NAMES[0];
}

namespace
{
	// NAME function codes (ISO 11783-5)
	constexpr std::uint8_t FUNCTION_VT = 29;
	constexpr std::uint8_t FUNCTION_TC = 130;
	constexpr std::uint8_t FUNCTION_TECU = 134;

	DevicePicture class_picture(std::uint8_t deviceClass)
	{
		switch (deviceClass)
		{
			case 1:
				return DevicePicture::Tractor;
			case 2:
			case 3:
				return DevicePicture::Cultivator;
			case 4:
				return DevicePicture::Seeder;
			case 5:
				return DevicePicture::Spreader;
			case 6:
				return DevicePicture::Sprayer;
			default:
				return DevicePicture::Implement;
		}
	}

	std::string address_text(const BusDevice &device)
	{
		return "Address " + std::to_string(device.address) + " · maker " + std::to_string(device.manufacturer);
	}

	const BusDevice *at_address(const std::vector<BusDevice> &devices, std::uint8_t address, std::uint8_t functionCode)
	{
		const auto found = std::find_if(devices.begin(), devices.end(), [&](const BusDevice &device) { return device.address == address && device.functionCode == functionCode; });
		return found == devices.end() ? nullptr : &*found;
	}
} // namespace

std::vector<DeviceRow> device_rows(const DevicesInputs &in)
{
	std::vector<DeviceRow> rows;
	std::vector<BusDevice> others = in.others;
	std::sort(others.begin(), others.end(), [](const BusDevice &a, const BusDevice &b) { return a.address < b.address; });

	DeviceRow tc{ DevicePicture::TaskController, UiColour::Green, "Task controller", "", "" };
	tc.lineA = in.tcAddress ? "This program · address " + std::to_string(*in.tcAddress) + " · TC version " + std::to_string(in.tcVersion) : "This program · could not claim an address";
	if (in.tcAddress == PRIMARY_TC_ADDRESS)
	{
		tc.lineB = "Primary task controller";
	}
	else
	{
		tc.colour = UiColour::Red;
		const BusDevice *primary = at_address(others, PRIMARY_TC_ADDRESS, FUNCTION_TC);
		tc.lineB = primary ? "Not primary: the one at " + std::to_string(PRIMARY_TC_ADDRESS) + " is maker " + std::to_string(primary->manufacturer) : "Not primary: it does not have address " + std::to_string(PRIMARY_TC_ADDRESS);
	}
	rows.push_back(tc);

	DeviceRow tecu{ DevicePicture::Tractor, UiColour::Green, "Tractor ECU", "", "" };
	const BusDevice *primaryTecu = at_address(others, PRIMARY_TECU_ADDRESS, FUNCTION_TECU);
	switch (in.tecu)
	{
		case OwnTecu::Running:
			tecu.lineA = "This program · address " + std::to_string(PRIMARY_TECU_ADDRESS);
			break;
		case OwnTecu::TurnedOff:
			tecu.colour = UiColour::Grey;
			tecu.lineA = "This program: turned off in Settings";
			break;
		case OwnTecu::ClaimFailed:
			tecu.colour = UiColour::Red;
			tecu.lineA = "This program: could not claim address " + std::to_string(PRIMARY_TECU_ADDRESS);
			break;
	}
	if (OwnTecu::Running == in.tecu)
	{
		tecu.lineB = "Primary Tractor ECU · sends " + in.speedText;
	}
	else if (primaryTecu)
	{
		tecu.lineB = "Primary: maker " + std::to_string(primaryTecu->manufacturer) + " at address " + std::to_string(PRIMARY_TECU_ADDRESS);
	}
	else
	{
		tecu.lineB = "No Tractor ECU at address " + std::to_string(PRIMARY_TECU_ADDRESS);
	}
	rows.push_back(tecu);

	std::vector<ImplementEntry> implements = in.implements;
	std::sort(implements.begin(), implements.end(), [](const ImplementEntry &a, const ImplementEntry &b) { return a.address < b.address; });
	for (const auto &implement : implements)
	{
		DeviceRow row{ class_picture(implement.deviceClass), implement.fault.empty() ? UiColour::Green : UiColour::Red, implement.name, "", "" };
		row.lineA = (implement.fault.empty() ? std::string("Connected to this task controller") : implement.fault) + " · address " + std::to_string(implement.address);
		row.lineB = std::string(device_class_name(implement.deviceClass)) + " · " + std::to_string(implement.sections) + (1 == implement.sections ? " section" : " sections") + (implement.software.empty() ? "" : " · software " + implement.software);
		rows.push_back(row);
	}

	if (in.vtAddress)
	{
		rows.push_back({ DevicePicture::Terminal, UiColour::Green, "Virtual terminal", "Address " + std::to_string(*in.vtAddress) + " · VT version " + in.vtVersion, in.vtScreen });
	}

	const auto isImplement = [&](std::uint8_t address) {
		return std::any_of(implements.begin(), implements.end(), [&](const ImplementEntry &implement) { return implement.address == address; });
	};
	for (const auto &device : others)
	{
		if (FUNCTION_TC == device.functionCode)
		{
			const bool primary = PRIMARY_TC_ADDRESS == device.address;
			rows.push_back({ DevicePicture::TaskController, primary ? UiColour::Amber : UiColour::Grey, "Other task controller", address_text(device) + " · TC number " + std::to_string(device.functionInstance + 1), primary ? "Primary task controller" : "Not primary" });
		}
	}
	for (const auto &device : others)
	{
		if (FUNCTION_TECU == device.functionCode)
		{
			rows.push_back({ DevicePicture::Tractor, UiColour::Grey, "Other Tractor ECU", address_text(device) + " · instance " + std::to_string(device.functionInstance), PRIMARY_TECU_ADDRESS == device.address ? "Primary Tractor ECU" : "Not primary" });
		}
	}
	for (const auto &device : others)
	{
		if (FUNCTION_VT == device.functionCode && in.vtAddress != device.address)
		{
			rows.push_back({ DevicePicture::Terminal, UiColour::Grey, "Other virtual terminal", address_text(device) + " · VT number " + std::to_string(device.functionInstance + 1), "Not used by this task controller" });
		}
	}
	for (const auto &device : others)
	{
		if (FUNCTION_TC != device.functionCode && FUNCTION_TECU != device.functionCode && FUNCTION_VT != device.functionCode && !isImplement(device.address))
		{
			rows.push_back({ class_picture(device.deviceClass), UiColour::Grey, device_class_name(device.deviceClass), address_text(device) + " · function " + std::to_string(device.functionCode), "Not connected to this task controller" });
		}
	}
	return rows;
}

std::size_t device_page_count(std::size_t rows)
{
	return std::max<std::size_t>(1, (rows + DEVICE_ROWS_PER_PAGE - 1) / DEVICE_ROWS_PER_PAGE);
}

std::string devices_title(std::size_t page, std::size_t pages)
{
	return pages > 1 ? "Devices " + std::to_string(page + 1) + "/" + std::to_string(pages) : "Devices";
}
