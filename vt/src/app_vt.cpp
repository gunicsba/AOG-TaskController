/**
 * @brief The Virtual Terminal side of the main application class
 */
#include "app.hpp"

#include "AOG_TC_iop_data.hpp"
#include "isobus/isobus/can_network_manager.hpp"
#include "isobus/isobus/isobus_device_descriptor_object_pool_helpers.hpp"
#include "isobus/utility/iop_file_interface.hpp"
#include "isobus/utility/system_timing.hpp"

#include "task_controller.hpp"
#include "vt_keys.hpp"

#include "AOG_TC.iop.h"

#include "logging_utils.hpp"
#include "rate_page.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <mutex>
#include <optional>

namespace
{
	using ClientMap = std::map<std::shared_ptr<isobus::ControlFunction>, ClientState>;

	constexpr std::uint8_t FILL_ATTRIBUTE = 7;
	constexpr std::uint8_t RECTANGLE_FILL_ATTRIBUTE = 5;
	// Must match the colour the pool gives the Working Set
	constexpr std::uint8_t WORKING_SET_COLOUR = 7;
	// Blue, not the header's navy: the dark green logo is hard to see on navy
	constexpr std::uint8_t DEVELOPER_TILE_COLOUR = 9;
	constexpr std::uint32_t VT_REFRESH_MS = 100;
	constexpr std::uint32_t BAR_REFRESH_MS = 200;
	constexpr std::uint8_t FONT_ATTRIBUTE = 4;
	constexpr std::uint8_t LINE_ATTRIBUTE = 1;
	constexpr const char *VT_VERSIONS[] = { "2", "3", "4", "5", "6" };
	constexpr std::uint32_t RATE_REFUSAL_MS = 5000;

	std::string subnet_text(const std::array<std::uint8_t, 3> &subnet)
	{
		return std::to_string(subnet[0]) + "." + std::to_string(subnet[1]) + "." + std::to_string(subnet[2]);
	}

	/// @returns the implements with sections, in address order
	std::vector<ClientMap::iterator> implements_with_sections(ClientMap &clients)
	{
		std::vector<ClientMap::iterator> found;
		for (auto client = clients.begin(); client != clients.end(); ++client)
		{
			if (client->second.get_number_of_sections() > 0)
			{
				found.push_back(client);
			}
		}
		std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a->first->get_address() < b->first->get_address(); });
		return found;
	}

	/// @returns the implement the Sections page (and Home) shows: the page-th one with sections
	ClientMap::iterator shown_implement(ClientMap &clients, std::size_t page)
	{
		const auto withSections = implements_with_sections(clients);
		return withSections.empty() ? clients.begin() : withSections[page % withSections.size()];
	}

	/// @returns a property of the implement's connector: its value in the DDOP, else the value the implement reported
	/// when the DDOP declares it as process data
	std::optional<std::int32_t> connector_property(ClientState &implement, isobus::DataDescriptionIndex ddi)
	{
		using namespace isobus::task_controller_object;
		auto &pool = implement.get_pool();
		for (std::uint16_t i = 0; i < pool.size(); ++i)
		{
			const auto object = pool.get_object_by_index(i);
			if (!object || ObjectTypes::DeviceElement != object->get_object_type())
			{
				continue;
			}
			const auto element = std::static_pointer_cast<DeviceElementObject>(object);
			if (DeviceElementObject::Type::Connector != element->get_type())
			{
				continue;
			}
			for (std::uint16_t child = 0; child < element->get_number_child_objects(); ++child)
			{
				const auto property = pool.get_object_by_id(element->get_child_object_id(child));
				if (property && ObjectTypes::DeviceProperty == property->get_object_type())
				{
					const auto deviceProperty = std::static_pointer_cast<DevicePropertyObject>(property);
					if (static_cast<std::uint16_t>(ddi) == deviceProperty->get_ddi())
					{
						return deviceProperty->get_value();
					}
				}
			}
			return implement.get_reported_value(element->get_element_number(), static_cast<std::uint16_t>(ddi));
		}
		return std::nullopt;
	}

	std::optional<std::int32_t> connector_x_mm(ClientState &implement)
	{
		return connector_property(implement, isobus::DataDescriptionIndex::DeviceElementOffsetX);
	}

	/// @returns the fore/aft offset of a boom: from the DDOP, else as the implement reported it
	std::optional<std::int32_t> boom_x_mm(const isobus::DeviceDescriptorObjectPoolHelper::Boom &boom, const ClientState &implement)
	{
		if (boom.xOffset_mm)
		{
			return boom.xOffset_mm.get();
		}
		return implement.get_reported_value(boom.elementNumber, static_cast<std::uint16_t>(isobus::DataDescriptionIndex::DeviceElementOffsetX));
	}

	/// @returns the fore/aft offset of the boom that is, or holds, the given element
	std::optional<std::int32_t> boom_x_mm(const isobus::DeviceDescriptorObjectPoolHelper::Implement &geometry, std::uint16_t elementNumber, const ClientState &implement)
	{
		for (const auto &boom : geometry.booms)
		{
			bool holds = boom.elementNumber == elementNumber;
			for (const auto &section : boom.sections)
			{
				holds = holds || section.elementNumber == elementNumber;
			}
			for (const auto &subBoom : boom.subBooms)
			{
				holds = holds || subBoom.elementNumber == elementNumber;
			}
			if (holds)
			{
				return boom_x_mm(boom, implement);
			}
		}
		return std::nullopt;
	}

	/// @returns a label for the device element with the given element number: its designator; when that is empty,
	/// the designator of a Bin element under it (real DDOPs name the product on the Bin); else its parent's designator
	std::string element_label(isobus::DeviceDescriptorObjectPool &pool, std::uint16_t elementNumber)
	{
		using namespace isobus::task_controller_object;
		std::shared_ptr<DeviceElementObject> element;
		for (std::uint16_t i = 0; i < pool.size() && !element; ++i)
		{
			const auto object = pool.get_object_by_index(i);
			if (object && ObjectTypes::DeviceElement == object->get_object_type() &&
			    std::static_pointer_cast<DeviceElementObject>(object)->get_element_number() == elementNumber)
			{
				element = std::static_pointer_cast<DeviceElementObject>(object);
			}
		}
		if (!element)
		{
			return "";
		}
		if (!element->get_designator().empty())
		{
			return element->get_designator();
		}
		for (std::uint16_t i = 0; i < pool.size(); ++i)
		{
			const auto object = pool.get_object_by_index(i);
			if (!object || ObjectTypes::DeviceElement != object->get_object_type())
			{
				continue;
			}
			const auto child = std::static_pointer_cast<DeviceElementObject>(object);
			if (DeviceElementObject::Type::Bin == child->get_type() && child->get_parent_object() == element->get_object_id() && !child->get_designator().empty())
			{
				return child->get_designator();
			}
		}
		const auto parent = pool.get_object_by_id(element->get_parent_object());
		if (parent && ObjectTypes::DeviceElement == parent->get_object_type())
		{
			return std::static_pointer_cast<DeviceElementObject>(parent)->get_designator();
		}
		return "";
	}

	/// @returns one view per AgOpenGPS section: what the implement sections that follow only it show, so a wide
	/// strip covering several AgOpenGPS sections does not paint them all
	std::vector<SectionView> aog_section_views(const ClientState &implement, const std::vector<SectionView> &views)
	{
		const std::uint8_t count = implement.get_number_of_aog_sections();
		std::vector<std::vector<SectionView>> narrow(count);
		std::vector<std::vector<SectionView>> wide(count);
		for (std::uint8_t i = 0; i < views.size() && i < implement.get_number_of_sections(); ++i)
		{
			const auto aogSections = implement.get_aog_sections_for_section(i);
			for (const auto aogSection : aogSections)
			{
				if (aogSection < count)
				{
					(1 == aogSections.size() ? narrow : wide)[aogSection].push_back(views[i]);
				}
			}
		}
		std::vector<SectionView> out;
		for (std::uint8_t a = 0; a < count; ++a)
		{
			const auto &from = narrow[a].empty() ? wide[a] : narrow[a];
			const auto has = [&from](SectionView view) { return std::find(from.begin(), from.end(), view) != from.end(); };
			SectionView view = SectionView::Off;
			for (const SectionView candidate : { SectionView::ShouldBeOn, SectionView::ShouldBeOff, SectionView::Manual, SectionView::On })
			{
				if (has(candidate))
				{
					view = candidate;
					break;
				}
			}
			out.push_back(view);
		}
		return out;
	}

	/// @returns one entry per boom (element with its own condensed section DDIs) that has sections
	std::vector<BoomInput> boom_inputs(ClientState &implement)
	{
		std::vector<BoomInput> booms;
		const auto geometry = isobus::DeviceDescriptorObjectPoolHelper::get_implement_geometry(implement.get_pool());
		for (const auto &owner : implement.get_condensed_owners())
		{
			if (0 == owner.count)
			{
				continue;
			}
			BoomInput boom;
			boom.label = element_label(implement.get_pool(), owner.elementNumber);
			if (boom.label.empty())
			{
				boom.label = "Boom " + std::to_string(booms.size() + 1);
			}
			boom.firstSection = owner.firstSection;
			boom.count = owner.count;
			boom.xOffset_mm = boom_x_mm(geometry, owner.elementNumber, implement);
			booms.push_back(boom);
		}
		// Front to back when every boom has its place, so the gaps between the rows are the distances
		if (std::all_of(booms.begin(), booms.end(), [](const BoomInput &boom) { return boom.xOffset_mm.has_value(); }))
		{
			std::stable_sort(booms.begin(), booms.end(), [](const BoomInput &a, const BoomInput &b) { return *a.xOffset_mm > *b.xOffset_mm; });
		}
		return booms;
	}


	std::uint16_t fill_for(UiColour colour)
	{
		switch (colour)
		{
			case UiColour::Green:
				return FillGreen;
			case UiColour::Red:
				return FillRed;
			case UiColour::Amber:
				return FillAmber;
			default:
				return FillGrey;
		}
	}

	const char *vt_version_text(const isobus::VirtualTerminalClient &vt)
	{
		const auto version = static_cast<std::size_t>(vt.get_connected_vt_version());
		return version < std::size(VT_VERSIONS) ? VT_VERSIONS[version] : "?";
	}

	constexpr std::uint16_t DEVICE_SEPARATOR_WIDTH = 448;

	std::uint16_t device_picture(DevicePicture picture)
	{
		switch (picture)
		{
			case DevicePicture::TaskController:
				return PicTaskController;
			case DevicePicture::Tractor:
				return PicTractor;
			case DevicePicture::Terminal:
				return PicTerminal;
			case DevicePicture::Seeder:
				return PicSeeder;
			case DevicePicture::Sprayer:
				return PicSprayer;
			case DevicePicture::Spreader:
				return PicSpreader;
			case DevicePicture::Cultivator:
				return PicCultivator;
			case DevicePicture::Implement:
				break;
		}
		return PicImplement;
	}

	std::string describe_vt(const isobus::VirtualTerminalClient &vt)
	{
		return "screen=" + std::to_string(vt.get_number_x_pixels()) + "x" + std::to_string(vt.get_number_y_pixels()) +
		  ", softkey=" + std::to_string(vt.get_softkey_x_axis_pixels()) + "x" + std::to_string(vt.get_softkey_y_axis_pixels()) +
		  ", virtual softkeys=" + std::to_string(vt.get_number_virtual_softkeys()) +
		  ", physical softkeys=" + std::to_string(vt.get_number_physical_softkeys());
	}
} // namespace

void Application::setup_vt_client()
{
	vtDataMask = MaskHome;
	vtObjectPool.assign(std::begin(AOG_TC_IOP_DATA), std::end(AOG_TC_IOP_DATA));
	log("VT") << "Loaded embedded object pool (" << vtObjectPool.size() << " bytes)" << std::endl;

	const isobus::NAMEFilter filterVirtualTerminal(isobus::NAME::NAMEParameters::FunctionCode, static_cast<std::uint8_t>(isobus::NAME::Function::VirtualTerminal));
	const auto partnerVT = isobus::CANNetworkManager::CANNetwork.create_partnered_control_function(0, { filterVirtualTerminal });

	vtClient = std::make_shared<isobus::VirtualTerminalClient>(partnerVT, tcCF);
	vtCommands = std::make_unique<VtCommandCache>(vtClient, WorkingSet);

	// Include the scaling contract in the VT cache key so terminals do not
	// reuse an unscaled pool stored by an older build with the same IOP bytes.
	auto poolVersionData = vtObjectPool;
	const std::string scalingCacheSalt =
	  "scaled:" + std::to_string(ISO_MASK_SIZE) + ":" + std::to_string(ISO_DESIGNATOR_HEIGHT) + ":v2";
	poolVersionData.insert(poolVersionData.end(), scalingCacheSalt.begin(), scalingCacheSalt.end());
	const std::string poolHash = isobus::IOPFileInterface::hash_object_pool_to_version(poolVersionData);
	vtClient->set_object_pool(0, vtObjectPool.data(), static_cast<std::uint32_t>(vtObjectPool.size()), poolHash);
	vtClient->set_object_pool_scaling(0, ISO_MASK_SIZE, ISO_DESIGNATOR_HEIGHT);

	vtClient->get_vt_soft_key_event_dispatcher().add_listener([this](const isobus::VirtualTerminalClient::VTKeyEvent &event) {
		queue_vt_soft_key(event);
	});
	vtClient->get_vt_button_event_dispatcher().add_listener([this](const isobus::VirtualTerminalClient::VTKeyEvent &event) {
		log("VT") << "Button event, key=" << static_cast<int>(event.keyNumber) << std::endl;
		if (const auto action = vt_keys::button_action(event))
		{
			const std::lock_guard<std::mutex> lock(vtEventsMutex);
			pendingVtKeys.push_back(*action);
		}
	});
	vtClient->get_vt_change_numeric_value_event_dispatcher().add_listener([this](const isobus::VirtualTerminalClient::VTChangeNumericValueEvent &event) {
		if (SetNmea == event.objectID || SetTecu == event.objectID || SetScOnConnect == event.objectID || SetScOnField == event.objectID || TestSpeed == event.objectID ||
		    SetKeyList == event.objectID || SetValueBool == event.objectID || SetValueNumber == event.objectID)
		{
			const std::lock_guard<std::mutex> lock(vtEventsMutex);
			pendingVtValues[event.objectID] = event.value;
		}
	});
	vtClient->get_vt_change_string_value_event_dispatcher().add_listener([this](const isobus::VirtualTerminalClient::VTChangeStringValueEvent &event) {
		if (SetValueString == event.objectID)
		{
			const std::lock_guard<std::mutex> lock(vtEventsMutex);
			pendingVtEditorText = event.value;
		}
	});

	log("VT") << "VT client created; waiting for a VT server on the bus." << std::endl;
}

void Application::queue_vt_soft_key(const isobus::VirtualTerminalClient::VTKeyEvent &event)
{
	const auto action = vt_keys::soft_key_action(event);
	const bool settingsKey = KeySettings == event.objectID;
	if (action || settingsKey)
	{
		const std::lock_guard<std::mutex> lock(vtEventsMutex);
		if (action)
		{
			pendingVtKeys.push_back(*action);
		}
		if (settingsKey)
		{
			pendingSettingsKey.push_back({ static_cast<DeveloperMode::KeyActivation>(event.keyEvent), isobus::SystemTiming::get_timestamp_ms() });
		}
	}
}

void Application::update_vt_client()
{
	if (!vtClientStarted)
	{
		try_start_vt_client();
		return;
	}

	vtClient->update();
	process_vt_events();

	if (!vtClient->get_is_connected())
	{
		handle_vt_disconnected();
		return;
	}

	const bool firstRun = !vtWasConnected;
	if (firstRun)
	{
		vtWasConnected = true;
		vtDisconnectedSinceMs = 0;
		vtConnectionWarningLogged = false;
		log_vt_capabilities();
		vtClient->send_enable_disable_object(
		  SetNmea,
		  nmea2000MessageInterface ? isobus::VirtualTerminalClient::EnableDisableObjectCommand::EnableObject : isobus::VirtualTerminalClient::EnableDisableObjectCommand::DisableObject);
	}

	if (firstRun || isobus::SystemTiming::time_expired_ms(lastVtStatusUpdateMs, VT_REFRESH_MS))
	{
		update_vt_pages(firstRun);
		lastVtStatusUpdateMs = isobus::SystemTiming::get_timestamp_ms();
	}
}

void Application::process_vt_events()
{
	std::vector<std::uint16_t> keys;
	std::vector<SettingsKeyEvent> settingsKeys;
	std::map<std::uint16_t, std::uint32_t> values;
	std::optional<std::string> editorTyped;
	{
		const std::lock_guard<std::mutex> lock(vtEventsMutex);
		keys.swap(pendingVtKeys);
		settingsKeys.swap(pendingSettingsKey);
		values.swap(pendingVtValues);
		editorTyped.swap(pendingVtEditorText);
	}
	if (!keys.empty() || !settingsKeys.empty() || !values.empty() || editorTyped)
	{
		developerMode.pressed_on_vt(isobus::SystemTiming::get_timestamp_ms());
	}
	// The key list first, so a value typed in the same burst belongs to the newly selected key
	if (const auto list = values.find(SetKeyList); list != values.end())
	{
		handle_vt_numeric_value(list->first, list->second);
		values.erase(list);
	}
	for (const auto &[objectID, value] : values)
	{
		handle_vt_numeric_value(objectID, value);
	}
	if (editorTyped)
	{
		handle_vt_editor_text(*editorTyped);
	}
	// Queued VT commands survive a reconnect, so a press from before a VT timeout would change the mask in the next session
	if (vtClient->get_is_connected())
	{
		for (const SettingsKeyEvent &e : settingsKeys)
		{
			if (!developerMode.settings_key(e.activation, e.ms))
			{
				continue;
			}
			if (developerMode.is_on())
			{
				leave_developer_mode("Settings held 5 s");
			}
			else
			{
				enter_developer_mode();
			}
		}
		for (const std::uint16_t key : keys)
		{
			handle_vt_soft_key(key);
		}
	}
}

void Application::handle_vt_soft_key(std::uint16_t objectID)
{
	if (KeySettings != objectID)
	{
		developerRefusal.clear();
	}
	switch (objectID)
	{
		case KeyHome:
			vtDataMask = MaskHome;
			break;
		case KeySections:
			// Pressed again on the Sections page, it turns to the next implement; Home shows the same one
			if (MaskSections == vtDataMask)
			{
				sectionsPage++;
			}
			vtDataMask = MaskSections;
			break;
		case KeyDevices:
			// Pressed again on the Devices page, it turns to the next page
			devicesPage = (MaskDevices == vtDataMask) ? devicesPage + 1 : 0;
			vtDataMask = MaskDevices;
			break;
		case KeyEvents:
			vtDataMask = MaskEvents;
			break;
		case KeySettings:
			vtDataMask = MaskSettings;
			break;
		case KeyRate:
			vtDataMask = MaskRate;
			break;
		case RatePrev:
			if (ratePage > 0)
			{
				--ratePage;
			}
			ratePressed = RateAssignmentRow();
			break;
		case RateNext:
			++ratePage;
			ratePressed = RateAssignmentRow();
			break;
		case RateAskAgain:
			tcServer->ask_again_all();
			break;
		case KeyAlarmHome:
		case MaskAlarm:
			if (alarmShown)
			{
				alarmShown = false;
				vtDataMask = MaskHome;
				log("VT") << "Alarm closed by the operator" << std::endl;
			}
			break;
		case SetSave:
			save_editor_setting();
			break;
		case KeyAllOff:
			log("VT") << "All off pressed on the alarm: turning every section off" << std::endl;
			tcServer->turn_all_sections_off();
			add_event({ "", "All off requested", "All off pressed on the alarm", UiColour::Grey });
			break;
		default:
			if (developerMode.is_on() && objectID >= TapButton0 && objectID < TapButton0 + MAX_UI_SECTIONS)
			{
				const auto section = static_cast<std::uint8_t>(objectID - TapButton0);
				if (section < barSections && barSections <= MAX_UI_SECTIONS)
				{
					developerMode.toggle_section(section);
					feed_developer_demand();
					log("VT") << "Developer mode: section " << section + 1 << (developerMode.demand()[section] ? " on" : " off") << std::endl;
				}
			}
			else if (objectID >= RateElementButton0 && objectID < RateElementButton0 + RATE_ROWS_PER_PAGE)
			{
				const std::size_t row = objectID - RateElementButton0;
				if (row < rateShown.size())
				{
					ratePressed = rateShown[row];
				}
			}
			else if (objectID >= RateSourceButton0 && objectID < RateSourceButton0 + RATE_ROWS_PER_PAGE)
			{
				change_rate_source(objectID - RateSourceButton0);
			}
			break;
	}
}

void Application::handle_vt_numeric_value(std::uint16_t objectID, std::uint32_t value)
{
	if (TestSpeed == objectID)
	{
		if (developerMode.is_on())
		{
			// TestSpeed is in 0.1 km/h; 0.1 km/h = 1000/36 mm/s
			const auto speedMmPerS = static_cast<std::int32_t>(static_cast<std::uint64_t>(value) * 1000 / 36);
			set_tecu_speed(speedMmPerS);
			log("VT") << "Developer mode: test speed " << speedMmPerS << " mm/s" << std::endl;
			vtCommands->remember_number(TestSpeed, value);
		}
		return;
	}
	if (SetKeyList == objectID || SetValueBool == objectID || SetValueNumber == objectID)
	{
		handle_vt_editor_value(objectID, value);
		return;
	}
	const bool enabled = (value != 0);
	bool handled = true;
	bool saved = true;
	bool storedValue = false;
	switch (objectID)
	{
		case SetNmea:
			if (nmea2000MessageInterface)
			{
				saved = settings->set_nmea_send_enabled(enabled);
				if (saved)
				{
					nmea2000MessageInterface->set_enable_sending_cog_sog_cyclically(enabled);
				}
			}
			else
			{
				saved = false;
			}
			storedValue = settings->is_nmea_send_enabled();
			break;
		case SetTecu:
			saved = settings->set_tecu_enabled(enabled);
			storedValue = settings->is_tecu_enabled();
			break;
		case SetScOnConnect:
			saved = settings->set_section_control_on_connect(enabled);
			if (saved)
			{
				tcServer->set_section_control_on_connect(enabled);
			}
			storedValue = settings->is_section_control_on_connect();
			break;
		case SetScOnField:
			saved = settings->set_section_control_on_field_open(enabled);
			storedValue = settings->is_section_control_on_field_open();
			break;
		default:
			handled = false;
			break;
	}
	if (handled)
	{
		log("VT") << (saved ? "Saved" : "Failed to save") << " configuration object " << objectID << " = " << enabled << std::endl;
		// The VT shows the new value already; the sender takes the value back if it was not saved
		vtCommands->remember_number(objectID, value);
		vtCommands->number(objectID, storedValue ? 1U : 0U);
	}
}

void Application::change_rate_source(std::size_t row)
{
	if (row >= rateShown.size() || 0 == rateShown[row].ddi)
	{
		return;
	}
	const RateAssignmentRow &shown = rateShown[row];
	const RateAssignmentSnapshot snapshot = tcServer->get_rate_assignments(vtUnits);
	const RateAssignmentRow *current = find_rate_row(snapshot, shown);
	const RateSourceChoice next = next_rate_source(current ? *current : shown, snapshot.sources);
	const RateAssignResult result = tcServer->set_rate_assignment(shown.clientName, shown.elementNumber, shown.ddi, next.mode, next.source);
	rateRefusal = MyTCServer::rate_assign_result_text(result);
	rateRefusedMs = isobus::SystemTiming::get_timestamp_ms();
}

void Application::try_start_vt_client()
{
	const auto vtPartner = vtClient->get_partner_control_function();
	if (vtPartner && vtPartner->get_address_valid())
	{
		vtClient->initialize(false);
		vtClientStarted = true;
		vtDisconnectedSinceMs = isobus::SystemTiming::get_timestamp_ms();
		log("VT") << "VT server detected at address " << static_cast<int>(vtPartner->get_address()) << ", VT client initialized (manual update mode)." << std::endl;
	}
}

void Application::handle_vt_disconnected()
{
	const bool sessionEnded = vtWasConnected || vtCommands->empty();
	if (vtWasConnected)
	{
		vtDisconnectedSinceMs = isobus::SystemTiming::get_timestamp_ms();
		vtConnectionWarningLogged = false;
	}
	else if (vtDisconnectedSinceMs == 0)
	{
		vtDisconnectedSinceMs = isobus::SystemTiming::get_timestamp_ms();
	}
	vtWasConnected = false;

	if ((!vtConnectionWarningLogged) &&
	    isobus::SystemTiming::time_expired_ms(vtDisconnectedSinceMs, 30000))
	{
		log("VT") << "WARNING: VT address was detected, but the client did not connect within 30 seconds. "
		          << "Reported VT capabilities: " << describe_vt(*vtClient)
		          << ". The pool requires six navigation softkeys. Check VT paging support and clear the terminal's cached/stored object pool before retrying."
		          << std::endl;
		vtConnectionWarningLogged = true;
	}

	if (sessionEnded)
	{
		vtCommands->reset();
		// Every VT session starts from the stored pool, where all bar slots are NULL and all section numbers blank
		for (std::uint8_t i = 0; i < MAX_UI_SECTIONS; ++i)
		{
			vtCommands->remember_number(HomeSlot0 + i, 0xFFFF);
			vtCommands->remember_number(SectionsSlot0 + i, 0xFFFF);
			vtCommands->remember_string(SectionsNumber0 + i, "");
		}
		barSections = 0xFF;
		if (developerMode.is_on())
		{
			leave_developer_mode("The VT disconnected");
		}
		developerMode.reset_key();
		developerRefusal.clear();
		alarmShown = false;
		alarmRaisedThisLoss = false;
		vtDataMask = MaskHome;
		ratePage = 0;
		rateShown.clear();
		rateRefusal.clear();
		{
			const std::lock_guard<std::mutex> lock(vtEventsMutex);
			pendingVtKeys.clear();
			pendingSettingsKey.clear();
		}
	}
}

void Application::log_vt_capabilities()
{
	const auto virtualSoftkeys = vtClient->get_number_virtual_softkeys();
	const auto physicalSoftkeys = vtClient->get_number_physical_softkeys();
	log("VT") << "Connected to VT version " << vt_version_text(*vtClient) << ": " << describe_vt(*vtClient) << std::endl;
	if (virtualSoftkeys < 6)
	{
		log("VT") << "WARNING: This object pool requires six virtual softkeys, but the VT reports "
		          << static_cast<int>(virtualSoftkeys) << "." << std::endl;
	}
	else if (physicalSoftkeys < 6)
	{
		log("VT") << "NOTICE: This object pool uses six navigation softkeys; this VT must provide softkey paging because it reports only "
		          << static_cast<int>(physicalSoftkeys) << " physical softkeys." << std::endl;
	}
}

void Application::add_event(UiEvent event)
{
	event.time = get_timestamp().substr(0, 5);
	events.add(std::move(event));
}

void Application::update_events()
{
	// get_clients() copies every pool, which is too much work for each pass of the main loop
	static std::uint32_t lastCheckMs = 0;
	if (!isobus::SystemTiming::time_expired_ms(lastCheckMs, VT_REFRESH_MS))
	{
		return;
	}
	lastCheckMs = isobus::SystemTiming::get_timestamp_ms();

	auto clients = tcServer->get_clients();
	const auto shown = shown_implement(clients, sectionsPage);
	const bool implementShown = shown != clients.end();

	const bool connected = 0 != lastAogPacketMs && !isobus::SystemTiming::time_expired_ms(lastAogPacketMs, AOG_CONNECTED_MS);
	if (connected && !aogSeen)
	{
		aogSeen = true;
		add_event({ "", "AgOpenGPS connected", "This PC " + udpConnections->get_local_ip_address(), UiColour::Green });
	}
	else if (aogSeen && !connected && !aogLostAtMs && !developerMode.is_on())
	{
		aogLostAtMs = lastAogPacketMs;
		std::uint32_t sectionsOn = 0;
		if (implementShown)
		{
			for (std::uint8_t i = 0; i < shown->second.get_number_of_sections(); ++i)
			{
				sectionsOn += (SectionState::ON == shown->second.get_section_actual_state(i)) ? 1 : 0;
			}
		}
		add_event({ "", "AgOpenGPS lost", sectionsOn > 0 ? "The implement reported " + std::to_string(sectionsOn) + " sections on" : "No sections were on", UiColour::Red, "aog", true });
	}
	else if (connected && aogLostAtMs)
	{
		events.resolve("aog");
		add_event({ "", "AgOpenGPS back", "Data was missing for " + std::to_string((lastAogPacketMs - *aogLostAtMs) / 1000) + " s", UiColour::Green });
		aogLostAtMs.reset();
	}

	const std::string subnetText = subnet_text(settings->get_subnet());
	const std::string ignoredSender = udpConnections->get_ignored_sender();
	if (ignoredSender.empty())
	{
		eventIgnoredSender.clear();
	}
	else if (ignoredSender != eventIgnoredSender)
	{
		add_event({ "", "AgOpenGPS on another subnet", "Sent from " + ignoredSender + ", not " + subnetText + ".x", UiColour::Red });
		eventIgnoredSender = ignoredSender;
	}

	const std::string pcNow = udpConnections->has_address_on_subnet() ? udpConnections->get_local_ip_address() : "";
	if (eventPcAddress && (pcNow != *eventPcAddress))
	{
		add_event({ "", "Network changed", pcNow.empty() ? "This PC has no address on " + subnetText + ".x" : "This PC is now " + pcNow, UiColour::Grey });
	}
	eventPcAddress = pcNow;

	const std::uint64_t implementName = implementShown ? shown->first->get_NAME().get_full_name() : 0;
	const bool sectionControlOn = implementShown && shown->second.is_section_control_enabled();
	if (implementName == scImplementName && sectionControlOn != scWasOn)
	{
		add_event({ "", sectionControlOn ? "Section control on" : "Section control off", derive_implement_details(shown->second).displayName, UiColour::Grey });
	}
	scImplementName = implementName;
	scWasOn = sectionControlOn;
}

void Application::update_mismatch_events(const std::vector<SectionView> &views, ClientState *implement, std::uint64_t implementName)
{
	const auto mismatched = [](SectionView view) { return SectionView::ShouldBeOn == view || SectionView::ShouldBeOff == view; };
	const auto key = [](std::size_t index) { return "mismatch:" + std::to_string(index + 1); };

	if (implementName != mismatchImplementName)
	{
		for (std::size_t i = 0; i < lastViews.size(); ++i)
		{
			if (mismatched(lastViews[i]))
			{
				events.resolve(key(i));
			}
		}
		lastViews.clear();
		mismatchImplementName = implementName;
	}

	const std::uint32_t nowMs = isobus::SystemTiming::get_timestamp_ms();
	std::vector<SectionView> newViews = views;
	for (std::size_t i = 0; i < views.size(); ++i)
	{
		const SectionView was = i < lastViews.size() ? lastViews[i] : SectionView::Off;
		const std::string number = std::to_string(i + 1);
		if (mismatched(views[i]) && views[i] != was)
		{
			events.resolve(key(i));
			mismatchSinceMs[i] = nowMs - SectionMismatchTracker::HOLD_MS;
			const std::string asker = developerMode.is_on() ? "The TC" : "AgOpenGPS";
			add_event({ "", "Section " + number + " not following", asker + (SectionView::ShouldBeOn == views[i] ? " asks on, the implement reports off" : " asks off, the implement reports on"), UiColour::Red, key(i), true });
		}
		else if (mismatched(was) && !mismatched(views[i]))
		{
			const auto index = static_cast<std::uint8_t>(i);
			if (!implement || implement->get_section_setpoint_state(index) != implement->get_section_actual_state(index))
			{
				newViews[i] = was;
				continue;
			}
			events.resolve(key(i));
			const std::string seconds = std::to_string((nowMs - mismatchSinceMs[i]) / 1000);
			add_event({ "", "Section " + number + " follows again", SectionView::ShouldBeOn == was ? "It was off for " + seconds + " s while asked on" : "It was on for " + seconds + " s while asked off", UiColour::Green });
		}
	}
	for (std::size_t i = views.size(); i < lastViews.size(); ++i)
	{
		if (mismatched(lastViews[i]))
		{
			events.resolve(key(i));
		}
	}
	lastViews = std::move(newViews);
}

UiInputs Application::gather_ui_inputs(ClientState *implement, std::uint64_t implementName)
{
	UiInputs inputs;
	if (0 != lastAogPacketMs)
	{
		inputs.aogSilentMs = isobus::SystemTiming::get_time_elapsed_ms(lastAogPacketMs);
	}
	inputs.aogSendsFieldName = aogSendsFieldName;
	inputs.fieldName = openFieldName;
	inputs.sectionDemandArriving = sectionDemand.is_arriving();
	inputs.xteRaw = lastXteValue;
	inputs.tcAddressOk = tcCF && tcCF->get_address_valid() && (tcCF->get_address() == PREFERRED_TC_ADDRESS);
	inputs.tecuClaimFailed = tecuClaimFailed;
	inputs.developerMode = developerMode.is_on();
	inputs.aogSubnet = subnet_text(settings->get_subnet());
	inputs.pcOnAogSubnet = udpConnections->has_address_on_subnet();
	inputs.pcAddress = udpConnections->get_pc_address();
	inputs.aogIgnoredSender = udpConnections->get_ignored_sender();

	std::vector<bool> setpoint;
	std::vector<bool> actual;
	if (implement)
	{
		inputs.implementPresent = true;
		inputs.implementName = derive_implement_details(*implement).displayName;
		inputs.sectionCount = implement->get_number_of_sections();
		inputs.sectionControlOn = implement->is_section_control_enabled();
		for (std::uint8_t section = 0; section < std::min<std::uint8_t>(inputs.sectionCount, MAX_UI_SECTIONS); ++section)
		{
			setpoint.push_back(SectionState::ON == implement->get_section_setpoint_state(section));
			actual.push_back(SectionState::ON == implement->get_section_actual_state(section));
		}
		for (std::uint8_t section = MAX_UI_SECTIONS; section < inputs.sectionCount; ++section)
		{
			if (SectionState::ON == implement->get_section_actual_state(section))
			{
				++inputs.reportedOnBeyondBars;
			}
		}
		inputs.workingWithoutDemand = sectionDemand.is_warned(implementName);
	}
	inputs.anySectionAsked = std::find(setpoint.begin(), setpoint.end(), true) != setpoint.end();

	const bool aogConnected = inputs.aogSilentMs && (*inputs.aogSilentMs < AOG_CONNECTED_MS);
	const bool checking = inputs.sectionControlOn && (inputs.developerMode || (aogConnected && inputs.sectionDemandArriving));
	inputs.sections = mismatchTracker.update(setpoint, actual, checking, isobus::SystemTiming::get_timestamp_ms(), inputs.sectionControlOn);
	return inputs;
}

void Application::update_vt_pages(bool full)
{
	auto clients = tcServer->get_clients();
	const auto shown = shown_implement(clients, sectionsPage);
	const std::size_t sectionPages = implements_with_sections(clients).size();
	vtCommands->string(SectionsTitle, sectionPages > 1 ? "Sections " + std::to_string(sectionsPage % sectionPages + 1) + "/" + std::to_string(sectionPages) : "Sections", SectionsTitle_LEN);
	ClientState *implement = (shown == clients.end()) ? nullptr : &shown->second;
	const std::uint64_t implementName = implement ? shown->first->get_NAME().get_full_name() : 0;
	const UiInputs inputs = gather_ui_inputs(implement, implementName);
	update_mismatch_events(inputs.sections, implement, implementName);
	const UiStatus status = compute_ui_status(inputs);
	update_vt_alarm(status);
	// VT commands go one at a time, so after a reconnect the page switch would otherwise wait behind every page's content
	vtCommands->active_mask(alarmShown ? MaskAlarm : vtDataMask);
	if (0 != lastRateControllerMs)
	{
		for (const std::uint16_t dataMask : { MaskHome, MaskSections, MaskDevices, MaskEvents, MaskSettings, MaskRate })
		{
			vtCommands->soft_key_mask(dataMask, SoftKeyMaskRate);
		}
	}
	homeSectionViews = implement ? aog_section_views(*implement, inputs.sections) : std::vector<SectionView>{};
	update_vt_home(status, implement);
	sectionsBoomRows = implement && boom_inputs(*implement).size() > 1;
	update_vt_sections(status, implement);
	update_vt_bars(homeSectionViews, inputs.sections, full);
	update_vt_boom_rows(implement, inputs.sections);
	update_vt_events();
	update_vt_rate();
	update_vt_devices(status, implement);
	update_vt_settings();
	update_vt_settings_editor(full);
	const bool developer = developerMode.is_on();
	vtCommands->shown(DeveloperGroup, developer);
	vtCommands->shown(DeveloperTapLayer, developer);
	vtCommands->attribute(HeaderBar, RECTANGLE_FILL_ATTRIBUTE, developer ? FillDeveloper : FillDark);
	vtCommands->background(WorkingSet, developer ? DEVELOPER_TILE_COLOUR : WORKING_SET_COLOUR);
	if (!developer)
	{
		vtCommands->number(TestSpeed, 0);
	}
}

void Application::update_vt_home(const UiStatus &status, ClientState *implement)
{
	const auto row = [this](std::uint16_t dot, std::uint16_t value, std::size_t capacity, const UiRow &uiRow) {
		vtCommands->attribute(dot, FILL_ATTRIBUTE, fill_for(uiRow.colour));
		vtCommands->string(value, uiRow.text, capacity);
	};
	row(HeaderDot, HeaderStatus, HeaderStatus_LEN, status.header);
	vtCommands->attribute(TileDot, FILL_ATTRIBUTE, fill_for(status.header.colour));
	row(RowAogDot, RowAogValue, RowAogValue_LEN, status.aog);
	row(RowImplementDot, RowImplementValue, RowImplementValue_LEN, status.implement);
	row(RowSectionControlDot, RowSectionControlValue, RowSectionControlValue_LEN, status.sectionControl);
	row(RowFieldDot, RowFieldValue, RowFieldValue_LEN, status.field);
	row(RowGuidanceDot, RowGuidanceValue, RowGuidanceValue_LEN, status.guidance);

	const auto &homeViews = homeSectionViews;
	const std::size_t homeOn = static_cast<std::size_t>(std::count_if(homeViews.begin(), homeViews.end(), [](SectionView view) { return SectionView::On == view || SectionView::ShouldBeOff == view; }));
	const std::int32_t widthMm = implement ? derive_implement_details(*implement).widthMm : 0;
	vtCommands->string(HomeSectionsCount, "Sections " + std::to_string(homeOn) + "/" + std::to_string(homeViews.size()), HomeSectionsCount_LEN);
	vtCommands->string(HomeWidth, widthMm > 0 ? "Working width " + format_metres(widthMm) : "", HomeWidth_LEN);
	const bool aogConnected = (UiColour::Green == status.aog.colour);
	vtCommands->string(HomeSpeed, (developerMode.is_on() || aogConnected) ? format_speed(lastSpeedValue) : "-- km/h", HomeSpeed_LEN);

	// The problem box is drawn over the hint, so the hint keeps its last text while the box is up
	if (status.problem.empty())
	{
		vtCommands->string(HomeHint, status.homeHint, HomeHint_LEN);
	}
	else
	{
		vtCommands->string(ProblemText, status.problem, ProblemText_LEN);
	}
	vtCommands->shown(ProblemBox, !status.problem.empty());
}

void Application::update_vt_alarm(const UiStatus &status)
{
	if (UiColour::Green == status.aog.colour)
	{
		alarmRaisedThisLoss = false;
	}

	if (status.alarm && !alarmRaisedThisLoss)
	{
		alarmShown = true;
		alarmRaisedThisLoss = true;
		log("VT") << "AgOpenGPS lost alarm raised: implement reports " << status.sectionsOn.text << " sections on" << std::endl;
	}
	else if (alarmShown && !status.alarm)
	{
		alarmShown = false;
		log("VT") << "AgOpenGPS lost alarm closed" << std::endl;
	}

	if (alarmShown)
	{
		vtCommands->string(AlarmText, "The implement reports\n" + status.sectionsOn.text + " sections on.\n\nCheck AgIO and the network cable,\nor press All off.", AlarmText_LEN);
	}
}

void Application::update_vt_sections(const UiStatus &status, ClientState *implement)
{
	const std::uint8_t sectionCount = implement ? implement->get_number_of_sections() : 0;
	std::string width = "No sections to switch";
	std::optional<std::int32_t> hitchToBoom;
	std::optional<std::int32_t> connectorType;
	if (implement)
	{
		auto &pool = implement->get_pool();
		const auto geometry = isobus::DeviceDescriptorObjectPoolHelper::get_implement_geometry(pool);
		const std::int32_t connectorX = connector_x_mm(*implement).value_or(0);
		connectorType = connector_property(*implement, isobus::DataDescriptionIndex::ConnectorType);
		// The boom nearest to the hitch is where the implement starts
		std::optional<std::int32_t> boomY;
		for (const auto &boom : geometry.booms)
		{
			const auto boomX = boom_x_mm(boom, *implement);
			if (!boomX || (boom.sections.empty() && boom.subBooms.empty()))
			{
				continue;
			}
			const std::int32_t fromHitch = *boomX - connectorX;
			if (!hitchToBoom || std::abs(fromHitch) < std::abs(*hitchToBoom))
			{
				hitchToBoom = fromHitch;
				boomY = boom.yOffset_mm ? std::optional<std::int32_t>(boom.yOffset_mm.get()) : std::nullopt;
			}
		}
		if (sectionCount > 0)
		{
			const std::int32_t widthMm = derive_implement_details(*implement).widthMm;
			width = widthMm > 0 ? "Working width " + format_metres(widthMm) : "";
			if (boomY && 0 != *boomY)
			{
				width += (width.empty() ? "" : ", ") + format_metres(std::abs(*boomY)) + (*boomY > 0 ? " right" : " left");
			}
			// The manufacturer's turn on/off times, from the booms or the device as the implement reported them
			std::vector<std::int32_t> onMs;
			std::vector<std::int32_t> offMs;
			for (std::uint16_t i = 0; i < pool.size(); ++i)
			{
				const auto object = pool.get_object_by_index(i);
				if (!object || isobus::task_controller_object::ObjectTypes::DeviceElement != object->get_object_type())
				{
					continue;
				}
				const auto elementNumber = std::static_pointer_cast<isobus::task_controller_object::DeviceElementObject>(object)->get_element_number();
				if (const auto on = implement->get_reported_value(elementNumber, static_cast<std::uint16_t>(isobus::DataDescriptionIndex::SCSetpointTurnOnTime)))
				{
					onMs.push_back(*on);
				}
				if (const auto off = implement->get_reported_value(elementNumber, static_cast<std::uint16_t>(isobus::DataDescriptionIndex::SCSetpointTurnOffTime)))
				{
					offMs.push_back(*off);
				}
			}
			const std::string times = turn_times_text(onMs, offMs);
			if (!times.empty())
			{
				width += (width.empty() ? "" : " · ") + times;
			}
		}
	}
	vtCommands->string(SectionsName, shorten(status.implement.text, SectionsName_LEN), SectionsName_LEN);
	vtCommands->string(SectionsWidth, to_latin1(width), SectionsWidth_LEN);

	const MountLayout mount = layout_mount(mount_kind(connectorType, hitchToBoom), hitchToBoom);
	vtCommands->shown(MountDiagram, nullptr != implement);
	vtCommands->position(MountTractor, MountDiagram, mount.tractorX, 0);
	vtCommands->position(MountBox, MountDiagram, mount.boxX, 14);
	vtCommands->size(MountRing, mount.ringX ? 12 : 0, mount.ringX ? 12 : 0);
	vtCommands->position(MountRing, MountDiagram, mount.ringX.value_or(0), 22);
	vtCommands->position(MountLine1, MountDiagram, mount.line1X, 27);
	vtCommands->size(MountLine1, mount.line1Width, mount.line1Width ? 2 : 0);
	vtCommands->position(MountLine2, MountDiagram, mount.line2X, 27);
	vtCommands->size(MountLine2, mount.line2Width, mount.line2Width ? 2 : 0);
	vtCommands->position(MountText1, MountDiagram, static_cast<std::int16_t>(mount.line1X + mount.line1Width / 2 - 40), 10);
	vtCommands->string(MountText1, mount.text1, MountText1_LEN);
	vtCommands->position(MountText2, MountDiagram, static_cast<std::int16_t>(mount.line2X + mount.line2Width / 2 - 40), 10);
	vtCommands->string(MountText2, mount.text2, MountText2_LEN);
	vtCommands->attribute(RowSectionsOnDot, FILL_ATTRIBUTE, fill_for(status.sectionsOn.colour));
	vtCommands->string(RowSectionsOnValue, status.sectionsOn.text, RowSectionsOnValue_LEN);
	vtCommands->string(SectionsHint, status.sectionsHint, SectionsHint_LEN);
}

void Application::update_vt_bars(const std::vector<SectionView> &homeViews, const std::vector<SectionView> &sectionViews, bool full)
{
	const auto homeSections = static_cast<std::uint8_t>(std::min<std::size_t>(homeViews.size(), MAX_UI_SECTIONS));
	const auto pageSections = static_cast<std::uint8_t>(std::min<std::size_t>(sectionViews.size(), MAX_UI_SECTIONS));
	const bool relayout = full || homeSections != barSections || pageSections != barSectionsPage || sectionsBoomRows != barBoomRows;
	if (relayout)
	{
		layout_vt_bars(homeSections, pageSections);
	}
	const bool showsBar = MaskHome == vtDataMask || MaskSections == vtDataMask;
	if (!showsBar || !(relayout || vtDataMask != barMask || isobus::SystemTiming::time_expired_ms(lastBarUpdateMs, BAR_REFRESH_MS)))
	{
		return;
	}
	const bool onHome = MaskHome == vtDataMask;
	const std::array<std::uint16_t, 5> glyphs = onHome ? std::array<std::uint16_t, 5>{ HomeGlyphOn, HomeGlyphOff, HomeGlyphShouldOn, HomeGlyphShouldOff, HomeGlyphManual } : std::array<std::uint16_t, 5>{ SectionsGlyphOn, SectionsGlyphOff, SectionsGlyphShouldOn, SectionsGlyphShouldOff, SectionsGlyphManual };
	const auto &views = onHome ? homeViews : sectionViews;
	const std::uint8_t sections = onHome ? homeSections : pageSections;
	for (std::uint8_t i = 0; i < sections && (onHome || !sectionsBoomRows); ++i)
	{
		// The glyph arrays are in SectionView order
		vtCommands->number((onHome ? HomeSlot0 : SectionsSlot0) + i, glyphs[static_cast<std::size_t>(views[i])]);
	}
	barMask = vtDataMask;
	lastBarUpdateMs = isobus::SystemTiming::get_timestamp_ms();
}

void Application::layout_vt_bars(std::uint8_t homeSections, std::uint8_t sectionsPageSections)
{
	const BarLayout homeLayout = layout_bar(homeSections);
	const BarLayout layout = layout_bar(sectionsPageSections);
	const std::uint8_t sections = sectionsPageSections;
	const std::uint16_t width = layout.width;
	bool ok = true;
	static constexpr struct
	{
		std::uint16_t parent, y, height, glyphOn, glyphOff, glyphShouldOn, glyphShouldOff, glyphManual;
		std::uint16_t blockOn, blockOff, blockShouldOn, markShouldOn, blockShouldOff, markShouldOff, blockManual, slot0;
	} bars[] = {
		{ MaskHome, 306, 30, HomeGlyphOn, HomeGlyphOff, HomeGlyphShouldOn, HomeGlyphShouldOff, HomeGlyphManual, HomeGlyphOnBlock, HomeGlyphOffBlock, HomeGlyphShouldOnBlock, HomeGlyphShouldOnMark, HomeGlyphShouldOffBlock, HomeGlyphShouldOffMark, HomeGlyphManualBlock, HomeSlot0 },
		{ MaskSections, 190, 40, SectionsGlyphOn, SectionsGlyphOff, SectionsGlyphShouldOn, SectionsGlyphShouldOff, SectionsGlyphManual, SectionsGlyphOnBlock, SectionsGlyphOffBlock, SectionsGlyphShouldOnBlock, SectionsGlyphShouldOnMark, SectionsGlyphShouldOffBlock, SectionsGlyphShouldOffMark, SectionsGlyphManualBlock, SectionsSlot0 }
	};
	for (const auto &bar : bars)
	{
		const bool home = MaskHome == bar.parent;
		const BarLayout &barLayout = home ? homeLayout : layout;
		const std::uint16_t width = barLayout.width;
		for (const std::uint16_t glyph : { bar.glyphOn, bar.glyphOff, bar.glyphShouldOn, bar.glyphShouldOff, bar.glyphManual })
		{
			ok &= vtCommands->size(glyph, width, bar.height);
		}
		ok &= vtCommands->size(bar.blockOn, width, bar.height);
		ok &= vtCommands->size(bar.blockOff, width, bar.height);
		ok &= vtCommands->size(bar.blockShouldOn, width, bar.height - 6);
		ok &= vtCommands->size(bar.blockShouldOff, width, bar.height - 6);
		ok &= vtCommands->size(bar.markShouldOn, width, 4);
		ok &= vtCommands->size(bar.markShouldOff, width, 4);
		ok &= vtCommands->size(bar.blockManual, width, bar.height);
		ok &= vtCommands->attribute(bar.blockOff, LINE_ATTRIBUTE, width >= 8 ? LineGrey2 : LineGrey1);
		ok &= vtCommands->attribute(bar.blockShouldOn, LINE_ATTRIBUTE, width >= 8 ? LineRed2 : LineRed1);
		const std::uint8_t shownSections = home ? homeSections : (sectionsBoomRows ? 0 : sections);
		for (std::uint8_t i = 0; i < MAX_UI_SECTIONS; ++i)
		{
			if (i < shownSections)
			{
				ok &= vtCommands->position(bar.slot0 + i, bar.parent, 16 + barLayout.x[i], bar.y);
			}
			else
			{
				ok &= vtCommands->number(bar.slot0 + i, 0xFFFF);
			}
		}
	}

	for (std::uint8_t i = 0; i < MAX_UI_SECTIONS; ++i)
	{
		const bool labelled = !sectionsBoomRows && i < sections && (layout.numbersInside || layout.labelBelow[i]);
		if (labelled)
		{
			const auto x = static_cast<std::int16_t>(16 + layout.x[i] + width / 2 - 12);
			ok &= vtCommands->attribute(SectionsNumber0 + i, FONT_ATTRIBUTE, layout.numbersInside ? FontNumberLarge : FontNumberSmall);
			ok &= vtCommands->size(SectionsNumber0 + i, 24, layout.numbersInside ? 16 : 12);
			ok &= vtCommands->position(SectionsNumber0 + i, MaskSections, x, layout.numbersInside ? 202 : 232);
		}
		ok &= vtCommands->string(SectionsNumber0 + i, labelled ? std::to_string(i + 1) : "", SectionsNumber0_LEN);
	}
	const bool numbersBelow = !sectionsBoomRows && sections > 0 && !layout.numbersInside;
	ok &= vtCommands->position(SectionsWidth, MaskSections, 16, numbersBelow ? 246 : 238);

	if (developerMode.is_on())
	{
		for (std::uint8_t i = 0; i < MAX_UI_SECTIONS; ++i)
		{
			ok &= vtCommands->size(TapButton0 + i, i < homeSections ? homeLayout.width : 0, i < homeSections ? 40 : 0);
			if (i < homeSections)
			{
				ok &= vtCommands->position(TapButton0 + i, DeveloperTapLayer, homeLayout.x[i], 0);
			}
		}
	}
	barSections = ok ? homeSections : 0xFF;
	barSectionsPage = ok ? sectionsPageSections : 0xFF;
	barBoomRows = sectionsBoomRows;
}

void Application::update_vt_boom_rows(ClientState *implement, const std::vector<SectionView> &views)
{
	vtCommands->shown(BoomRows, sectionsBoomRows);
	vtCommands->size(SectionsBoomLine, sectionsBoomRows ? 0 : 445, sectionsBoomRows ? 0 : 6);
	if (!sectionsBoomRows || !implement)
	{
		return;
	}
	std::vector<CellGeometry> geometry;
	for (const auto &section : implement->get_section_geometry())
	{
		geometry.push_back({ section.yOffset_mm, section.width_mm });
	}
	const BoomRowsLayout layout = layout_boom_rows(boom_inputs(*implement), geometry, 323, 96);
	const auto pitch = static_cast<std::int16_t>(layout.rowY.size() > 1 ? layout.rowY[1] - layout.rowY[0] : 0);
	for (std::uint8_t gap = 0; gap < BoomGap0_COUNT; ++gap)
	{
		const bool used = gap < layout.gaps.size();
		vtCommands->string(BoomGap0 + gap, used ? layout.gaps[gap] : "", BoomGap0_LEN);
		if (used)
		{
			// Between the two rows, where the eye goes from one boom to the next
			vtCommands->position(BoomGap0 + gap, BoomRows, 0, static_cast<std::int16_t>(layout.rowY[gap] + (layout.height + pitch) / 2 - 7));
		}
	}
	for (std::uint8_t row = 0; row < BoomLabel0_COUNT; ++row)
	{
		const bool used = row < layout.labels.size();
		vtCommands->string(BoomLabel0 + row, used ? shorten(layout.labels[row], BoomLabel0_LEN) : "", BoomLabel0_LEN);
		if (used)
		{
			const auto y = static_cast<std::int16_t>(layout.rowY[row] + (layout.height > 14 ? (layout.height - 14) / 2 : 0));
			vtCommands->position(BoomLabel0 + row, BoomRows, 46, y);
		}
	}
	for (std::uint8_t i = 0; i < BoomCell0_COUNT; ++i)
	{
		const auto cell = static_cast<std::uint16_t>(BoomCell0 + i);
		if (i >= layout.cells.size())
		{
			vtCommands->size(cell, 0, 0);
			continue;
		}
		const auto &c = layout.cells[i];
		vtCommands->position(cell, BoomRows, static_cast<std::int16_t>(122 + c.x), c.y);
		vtCommands->size(cell, c.width, layout.height);
		const SectionView view = c.section < views.size() ? views[c.section] : SectionView::Off;
		std::uint16_t fill = FillWhite;
		std::uint16_t line = LineDark;
		switch (view)
		{
			case SectionView::On:
				fill = FillGreen;
				break;
			case SectionView::Off:
				line = LineGrey2;
				break;
			case SectionView::ShouldBeOn:
				line = LineRed2;
				break;
			case SectionView::ShouldBeOff:
				fill = FillAmber;
				break;
			case SectionView::Manual:
				fill = FillGrey;
				break;
		}
		vtCommands->attribute(cell, RECTANGLE_FILL_ATTRIBUTE, fill);
		vtCommands->attribute(cell, LINE_ATTRIBUTE, line);
	}
}

void Application::update_vt_events()
{
	const auto &rows = events.rows();
	for (std::uint16_t i = 0; i < EventList::CAPACITY; ++i)
	{
		const UiEvent *row = i < rows.size() ? &rows[i] : nullptr;
		vtCommands->attribute(EventDot0 + i, FILL_ATTRIBUTE, row ? fill_for(row->colour) : FillWhite);
		vtCommands->string(EventTime0 + i, row ? to_latin1(row->time) : "", EventTime0_LEN);
		vtCommands->string(EventTitle0 + i, row ? to_latin1(row->title) : "", EventTitle0_LEN);
		vtCommands->string(EventDetail0 + i, row ? to_latin1(row->detail) : "", EventDetail0_LEN);
		vtCommands->string(EventActive0 + i, row && row->active ? "active" : "", EventActive0_LEN);
	}
}

void Application::update_vt_rate()
{
	if (!rateRefusal.empty() && isobus::SystemTiming::time_expired_ms(rateRefusedMs, RATE_REFUSAL_MS))
	{
		rateRefusal.clear();
	}
	const RateAssignmentSnapshot snapshot = tcServer->get_rate_assignments(vtUnits);
	const RateAssignmentRow *pressed = MaskRate == vtDataMask ? find_rate_row(snapshot, ratePressed) : nullptr;
	if (!pressed || pressed->hint.empty())
	{
		ratePressed = RateAssignmentRow();
	}
	const RatePage view = compute_rate_page(snapshot, ratePage, rateRefusal, pressed ? pressed->hint : std::string());
	ratePage = view.page;
	rateShown.resize(RATE_ROWS_PER_PAGE);
	for (std::uint16_t i = 0; i < RATE_ROWS_PER_PAGE; ++i)
	{
		if (i >= view.rows.size())
		{
			if (vtCommands->shown(RateRow0 + i, false))
			{
				rateShown[i] = RateAssignmentRow();
			}
			continue;
		}
		const RateRowText &row = view.rows[i];
		bool ok = vtCommands->shown(RateRow0 + i, true);
		ok &= vtCommands->string(RateElement0 + i, row.element, RateElement0_LEN);
		ok &= vtCommands->string(RateType0 + i, row.type, RateType0_LEN);
		ok &= vtCommands->string(RateSource0 + i, row.source, RateSource0_LEN);
		ok &= vtCommands->string(RateNow0 + i, row.now, RateNow0_LEN);
		if (ok)
		{
			rateShown[i] = snapshot.rows[view.page * RATE_ROWS_PER_PAGE + i];
		}
	}
	vtCommands->string(RateWarning, view.warning, RateWarning_LEN);
	vtCommands->string(RatePageText, std::to_string(view.page + 1) + " / " + std::to_string(view.pages), RatePageText_LEN);
	vtCommands->shown(RatePaging, view.pages > 1);
	vtCommands->shown(RateAskAgainGroup, view.canAskAgain);
}

void Application::update_vt_devices(const UiStatus &status, ClientState *implement)
{
	DevicesInputs in;
	if (tcCF && tcCF->get_address_valid())
	{
		in.tcAddress = tcCF->get_address();
	}
	in.tcVersion = settings->get_tc_version();
	in.tecu = tecuClaimFailed ? OwnTecu::ClaimFailed : (speedMessagesInterface ? OwnTecu::Running : OwnTecu::TurnedOff);
	in.speedText = format_speed(lastSpeedValue);
	const auto vt = vtClient->get_partner_control_function();
	if (vt && vt->get_address_valid())
	{
		in.vtAddress = vt->get_address();
	}
	in.vtVersion = vt_version_text(*vtClient);
	in.vtScreen = "Screen " + std::to_string(vtClient->get_number_x_pixels()) + " × " + std::to_string(vtClient->get_number_y_pixels()) + " · " + std::to_string(vtClient->get_number_virtual_softkeys()) + " soft keys";

	for (auto &[client, state] : tcServer->get_clients())
	{
		if (!client || !client->get_address_valid())
		{
			continue;
		}
		ImplementEntry entry;
		entry.address = client->get_address();
		entry.name = derive_implement_details(state).displayName;
		entry.deviceClass = client->get_NAME().get_device_class();
		entry.sections = state.get_number_of_sections();
		const auto device = state.get_pool().get_object_by_index(0);
		if (device && isobus::task_controller_object::ObjectTypes::Device == device->get_object_type())
		{
			entry.software = std::static_pointer_cast<isobus::task_controller_object::DeviceObject>(device)->get_software_version();
		}
		// The section control status is worked out for the implement the other pages show
		if (implement == &state && UiColour::Red == status.sectionControl.colour)
		{
			entry.fault = status.sectionControl.text;
		}
		in.implements.push_back(entry);
	}
	for (const auto &cf : isobus::CANNetworkManager::CANNetwork.get_control_functions(false))
	{
		if (!cf || !cf->get_address_valid() || isobus::ControlFunction::Type::Internal == cf->get_type())
		{
			continue;
		}
		const isobus::NAME name = cf->get_NAME();
		in.others.push_back({ cf->get_address(), name.get_function_code(), name.get_function_instance(), name.get_device_class(), name.get_manufacturer_code() });
	}

	const std::vector<DeviceRow> rows = device_rows(in);
	const std::size_t pages = device_page_count(rows.size());
	devicesPage %= pages;
	vtCommands->string(DevicesTitle, devices_title(devicesPage, pages), DevicesTitle_LEN);
	for (std::size_t slot = 0; slot < DEVICE_ROWS_PER_PAGE; slot++)
	{
		const std::size_t index = devicesPage * DEVICE_ROWS_PER_PAGE + slot;
		const auto id = static_cast<std::uint16_t>(slot);
		if (index >= rows.size())
		{
			vtCommands->size(DevDot0 + id, 0, 0);
			vtCommands->number(DevPicture0 + id, 0xFFFF);
			vtCommands->string(DevName0 + id, "", DevName0_LEN);
			vtCommands->string(DevLineA0 + id, "", DevLineA0_LEN);
			vtCommands->string(DevLineB0 + id, "", DevLineB0_LEN);
			continue;
		}
		const DeviceRow &row = rows[index];
		vtCommands->size(DevDot0 + id, 20, 20);
		vtCommands->attribute(DevDot0 + id, FILL_ATTRIBUTE, fill_for(row.colour));
		vtCommands->number(DevPicture0 + id, device_picture(row.picture));
		vtCommands->string(DevName0 + id, shorten(to_latin1(row.name), DevName0_LEN), DevName0_LEN);
		vtCommands->string(DevLineA0 + id, shorten(to_latin1(row.lineA), DevLineA0_LEN), DevLineA0_LEN);
		vtCommands->string(DevLineB0 + id, shorten(to_latin1(row.lineB), DevLineB0_LEN), DevLineB0_LEN);
	}
	// A separator is drawn below a row only when another row follows it
	for (std::size_t slot = 0; slot + 1 < DEVICE_ROWS_PER_PAGE; slot++)
	{
		const bool next = devicesPage * DEVICE_ROWS_PER_PAGE + slot + 1 < rows.size();
		vtCommands->size(DevSeparator0 + static_cast<std::uint16_t>(slot), next ? DEVICE_SEPARATOR_WIDTH : 0, 1);
	}
}

void Application::update_vt_settings()
{
	vtCommands->number(SetScOnConnect, settings->is_section_control_on_connect());
	vtCommands->number(SetScOnField, settings->is_section_control_on_field_open());
	vtCommands->number(SetTecu, settings->is_tecu_enabled());
	vtCommands->number(SetNmea, settings->is_nmea_send_enabled());
	vtCommands->string(SetTecuDetail, speedMessagesInterface && !settings->is_tecu_enabled() ? "Stays on until the task controller restarts" : "Applies after a restart", SetTecuDetail_LEN);
	std::string hint = "Changes are saved straight away.";
	if (!developerRefusal.empty())
	{
		hint = developerRefusal;
	}
	else if (developerMode.is_on() && !(tecuCF && tecuCF->get_address_valid()))
	{
		hint = "No Tractor ECU: the test speed is not sent.";
	}
	vtCommands->string(SetHint, hint, SetHint_LEN);
	vtCommands->string(SetAbout1, to_latin1("AOG Task Controller " + std::string(git_Describe())), SetAbout1_LEN);
	vtCommands->string(SetAbout2, to_latin1("AgOpenGPS network " + subnet_text(settings->get_subnet()) + ".x · This PC " + (udpConnections->has_address_on_subnet() ? udpConnections->get_local_ip_address() : "not on it")), SetAbout2_LEN);
}

namespace
{
	constexpr std::size_t SET_VALUE_STRING_LENGTH = 16; ///< Length of the SetValueString Input String in the pool
} // namespace

void Application::update_vt_settings_editor(bool full)
{
	const auto &rows = Settings::editable_settings();
	if (full)
	{
		for (std::size_t i = 0; i < SetKeyItem0_COUNT; ++i)
		{
			const auto item = static_cast<std::uint16_t>(SetKeyItem0 + i);
			vtCommands->string(item, i < rows.size() ? rows[i].key : "", SetKeyItem0_LEN);
			if (i >= rows.size())
			{
				// Without the empty items the list doesn't offer blank rows to pick
				vtClient->send_change_list_item(SetKeyList, static_cast<std::uint8_t>(i), 0xFFFF);
			}
		}
	}
	if (rows.empty())
	{
		return;
	}
	if (editorIndex >= rows.size())
	{
		editorIndex = 0;
	}
	const SettingDescription &row = rows[editorIndex];
	vtCommands->number(SetKeyList, static_cast<std::uint32_t>(editorIndex));
	vtCommands->shown(SetValueBoolGroup, SettingKind::Boolean == row.kind);
	vtCommands->shown(SetValueNumberGroup, SettingKind::Number == row.kind);
	vtCommands->shown(SetValueStringGroup, SettingKind::Text == row.kind);
	if (SettingKind::Text == row.kind)
	{
		vtCommands->string(SetValueString, to_latin1(editorText.value_or(settings->get_text(row.key).value_or(""))), SET_VALUE_STRING_LENGTH);
	}
	else
	{
		const std::int64_t value = editorNumber.value_or(settings->get_number(row.key).value_or(0));
		vtCommands->number(SettingKind::Boolean == row.kind ? SetValueBool : SetValueNumber, static_cast<std::uint32_t>(value));
	}

	std::string line1 = editorStatus;
	if (line1.empty())
	{
		if (editorNumber || editorText)
		{
			line1 = "Not saved yet: press Save";
		}
		else
		{
			line1 = "Now: " + settings->get_text(row.key).value_or("");
			if (SettingKind::Number == row.kind)
			{
				line1 += " (" + std::to_string(row.minimum) + " to " + std::to_string(row.maximum) + ")";
			}
		}
	}
	vtCommands->string(SetValueDetail1, to_latin1(line1), SetValueDetail1_LEN);
	vtCommands->string(SetValueDetail2, to_latin1(row.effect), SetValueDetail2_LEN);
}

void Application::handle_vt_editor_value(std::uint16_t objectID, std::uint32_t value)
{
	// The VT shows the value already
	vtCommands->remember_number(objectID, value);
	if (SetKeyList == objectID)
	{
		// An index past the keys (an item the VT kept) is not taken; the next update selects the old key again
		if (value < Settings::editable_settings().size() && value != editorIndex)
		{
			editorIndex = value;
			editorNumber.reset();
			editorText.reset();
			editorStatus.clear();
		}
		return;
	}
	editorNumber = static_cast<std::int64_t>(value);
	editorStatus.clear();
}

void Application::handle_vt_editor_text(const std::string &value)
{
	vtCommands->remember_string(SetValueString, value);
	// The VT pads the text to the field length
	const auto end = value.find_last_not_of(' ');
	editorText = (std::string::npos == end) ? std::string() : value.substr(0, end + 1);
	editorStatus.clear();
}

void Application::save_editor_setting()
{
	const auto &rows = Settings::editable_settings();
	if (editorIndex >= rows.size())
	{
		return;
	}
	const SettingDescription &row = rows[editorIndex];
	if (!editorNumber && !editorText)
	{
		editorStatus = "Nothing to save";
		return;
	}
	const SettingWrite result = (SettingKind::Text == row.kind) ? settings->set_text(row.key, editorText.value_or("")) :
	                                                              settings->set_number(row.key, editorNumber.value_or(0));
	switch (result)
	{
		case SettingWrite::Saved:
			editorStatus = "Saved: " + settings->get_text(row.key).value_or("");
			apply_saved_setting(row.key);
			break;
		case SettingWrite::Invalid:
			editorStatus = (SettingKind::Text == row.kind) ? "Not saved: invalid value" : "Not saved: " + std::to_string(row.minimum) + " to " + std::to_string(row.maximum) + " only";
			break;
		case SettingWrite::NotSaved:
			editorStatus = "Not saved: file error";
			break;
		case SettingWrite::UnknownKey:
			editorStatus = "Not saved: unknown key";
			break;
	}
	log("VT") << "Settings editor: " << row.key << " -> " << editorStatus << std::endl;
	// The input goes back to the stored value, also after a refused one
	editorNumber.reset();
	editorText.reset();
}

void Application::apply_saved_setting(const std::string &key)
{
	if ("nmeaSendEnabled" == key && nmea2000MessageInterface)
	{
		nmea2000MessageInterface->set_enable_sending_cog_sog_cyclically(settings->is_nmea_send_enabled());
	}
	else if ("sectionControlOnConnect" == key)
	{
		tcServer->set_section_control_on_connect(settings->is_section_control_on_connect());
	}
}
