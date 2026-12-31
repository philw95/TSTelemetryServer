/*
This file is part of TSTelemetryServer.

Copyright (C) 2024 OrkenWhite.

TSTelemetryServer is free software: you can redistribute it and/or modify it 
under the terms of the GNU Lesser General Public License as published by the 
Free Software Foundation, either version 3 of the License, 
or (at your option) any later version.

TSTelemetryServer is distributed in the hope that it will be useful, 
but WITHOUT ANY WARRANTY; without even the implied warranty of 
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. 
See the GNU Lesser General Public License for more details.

You should have received a copy of the 
GNU Lesser General Public License along with TSTelemetryServer. 
If not, see <https://www.gnu.org/licenses/>. 
*/


#include "scs_sdk/scssdk.h"
#include "scs_sdk/scssdk_telemetry.h"
#include "scs_sdk/eurotrucks2/scssdk_eut2.h"
#include "scs_sdk/eurotrucks2/scssdk_telemetry_eut2.h"
#include "scs_sdk/amtrucks/scssdk_ats.h"
#include "scs_sdk/amtrucks/scssdk_telemetry_ats.h"

#include "network_handler.h"
#include "telemetry.h"
#include "event_queue.h"
#include "json_telemetry_serializer.h"
#include "config_handler.h"
#include "scs_variable_saver.h"

#include <string.h>
#include <thread>
#include <deque>
#include <fstream>
#include <optional>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#define UNUSED(x)

/* Name of the optional file (next to the plugin library) listing extra channels */
#define EXTRA_CHANNELS_FILE "TSTelemetryServer_channels.txt"

/* Configurations that are large and not useful for clients, never stored generically */
static const char *const ignoredGenericConfigs[] = {"substances", "hshifter"};

/* Strings whose c_str() is handed to the game must outlive the registration */
static std::deque<std::string> channelNameStorage;
static std::deque<std::string> extraChannelKeys;

EventQueue eventQueue;
TelemetryFrame telemetryData = {};
bool frameChanged = true;

AbstractTelemetrySerializer *serializer = nullptr;

std::jthread *networkThread;

scs_log_t gameLog;

SCSAPI_VOID telemetry_frame_start(const scs_event_t UNUSED(event), const void *const UNUSED(event_info), scs_context_t UNUSED(context))
{
        /* Nothing useful here yet */
}

SCSAPI_VOID telemetry_frame_end(const scs_event_t UNUSED(event), const void *const UNUSED(event_info), scs_context_t UNUSED(context))
{
        if (frameChanged)
        {
                eventQueue.PushEvent(serializer->SerializeFrame(&telemetryData), EVENT_FRAME);
        }
        frameChanged = false;
}

SCSAPI_VOID telemetry_pause(const scs_event_t UNUSED(event), const void *const UNUSED(event_info), scs_context_t UNUSED(context))
{
        telemetryData.paused = !telemetryData.paused;
        frameChanged = true;
}

/* Converts any SCS value into the generic attribute variant.
   Vectors, orientations and placements are converted to readable strings. */
static std::optional<GAMEPLAY_ATTR_VARIANT> scs_value_to_variant(const scs_value_t &value)
{
        switch (value.type)
        {
        case SCS_VALUE_TYPE_string:
                return std::string(value.value_string.value ? value.value_string.value : "");
        case SCS_VALUE_TYPE_float:
                return value.value_float.value;
        case SCS_VALUE_TYPE_double:
                return value.value_double.value;
        case SCS_VALUE_TYPE_s32:
                return value.value_s32.value;
        case SCS_VALUE_TYPE_s64:
                return value.value_s64.value;
        case SCS_VALUE_TYPE_u32:
                return value.value_u32.value;
        case SCS_VALUE_TYPE_u64:
                return value.value_u64.value;
        case SCS_VALUE_TYPE_bool:
                return value.value_bool.value != 0;
        case SCS_VALUE_TYPE_fvector:
        {
                std::ostringstream s;
                s << value.value_fvector.x << "," << value.value_fvector.y << "," << value.value_fvector.z;
                return s.str();
        }
        case SCS_VALUE_TYPE_dvector:
        {
                std::ostringstream s;
                s << value.value_dvector.x << "," << value.value_dvector.y << "," << value.value_dvector.z;
                return s.str();
        }
        case SCS_VALUE_TYPE_euler:
        {
                std::ostringstream s;
                s << value.value_euler.heading << "," << value.value_euler.pitch << "," << value.value_euler.roll;
                return s.str();
        }
        default:
                return std::nullopt;
        }
}

/* Stores all attributes of a configuration without a dedicated handler */
static void store_generic_config(const scs_telemetry_configuration_t *info)
{
        for (const char *ignored : ignoredGenericConfigs)
        {
                if (strcmp(ignored, info->id) == 0)
                {
                        return;
                }
        }
        TelemetryAttributeMap attributes;
        for (auto attr = info->attributes; attr->name; ++attr)
        {
                auto value = scs_value_to_variant(attr->value);
                if (!value)
                {
                        continue;
                }
                std::string key(attr->name);
                if (attr->index != SCS_U32_NIL)
                {
                        key += "[" + std::to_string(attr->index) + "]";
                }
                attributes[key] = *value;
        }
        /* An empty attribute set means the configuration (e.g. bus job) is gone */
        if (attributes.empty())
        {
                telemetryData.configs.erase(info->id);
        }
        else
        {
                telemetryData.configs[info->id] = std::move(attributes);
        }
}

SCSAPI_VOID telemetry_configuration(const scs_event_t UNUSED(event), const void *const event_info, scs_context_t UNUSED(context))
{
        auto info = static_cast<const scs_telemetry_configuration_t*>(event_info);
        if (strcmp(SCS_TELEMETRY_CONFIG_truck, info->id) == 0)
        {
                ConfigHandler::HandleTruckConfig(info->attributes, &telemetryData.truck);
        }
        else if (strcmp(SCS_TELEMETRY_CONFIG_job, info->id) == 0)
        {
                ConfigHandler::HandleJobConfig(info->attributes, &telemetryData.job);
        }
        else if (strcmp(SCS_TELEMETRY_CONFIG_controls, info->id) == 0)
        {
                ConfigHandler::HandleControlConfig(info->attributes, &telemetryData.truck);
        }
        else if (strncmp(SCS_TELEMETRY_CONFIG_trailer, info->id, 7) == 0)
        {
                size_t id_len = strlen(info->id);
                if (id_len == 7)
                {
                        ConfigHandler::HandleTrailerConfig(info->attributes, &telemetryData.trailer[0]);
                }
                else
                {
                        std::string id(info->id);
                        int trailerId = atoi(id.substr(id.find(".") + 1).c_str());
                        if (trailerId > 9)
                        {
                                return;
                        }
                        ConfigHandler::HandleTrailerConfig(info->attributes, &telemetryData.trailer[trailerId]);
                }
        }
        else
        {
                /* bus_job, car_job and any configuration added by future game versions */
                store_generic_config(info);
        }
        frameChanged = true;
}

SCSAPI_VOID telemetry_gameplay(const scs_event_t UNUSED(event), const void *const event_info, scs_context_t UNUSED(context))
{
        auto info = static_cast<const scs_telemetry_gameplay_event_t*>(event_info);
        if (std::string(info->id).find("job") != std::string::npos)
        {
                telemetryData.job = {};
        }
        TelemetryGameplayEvent eventObj = {};
        eventObj.eventType = info->id;
        for (auto attr = info->attributes;attr->name; ++attr)
        {
                auto value = scs_value_to_variant(attr->value);
                if (value)
                {
                        eventObj.attributes[std::string(attr->name)] = *value;
                }
        }
        eventQueue.PushEvent(serializer->SerializeEvent(&eventObj), EVENT_GAMEPLAY);
}

SCSAPI_VOID channel_wrapper(scs_string_t name, scs_u32_t index, const scs_value_t *value, scs_context_t context)
{
        switch (value->type)
        {
        case SCS_VALUE_TYPE_bool:
                ScsVariableSaver::StoreScsBool(name, index, value, context);
                break;
        case SCS_VALUE_TYPE_double:
                ScsVariableSaver::StoreScsDouble(name, index, value, context);
                break;
        case SCS_VALUE_TYPE_float:
                ScsVariableSaver::StoreScsFloat(name, index, value, context);
                break;
        case SCS_VALUE_TYPE_s32:
                ScsVariableSaver::StoreScsS32(name, index, value, context);
                break;
        case SCS_VALUE_TYPE_s64:
                ScsVariableSaver::StoreScsS64(name, index, value, context);
                break;
        case SCS_VALUE_TYPE_u32:
                ScsVariableSaver::StoreScsU32(name, index, value, context);
                break;
        case SCS_VALUE_TYPE_u64:
                ScsVariableSaver::StoreScsU64(name, index, value, context);
                break;
        case SCS_VALUE_TYPE_string:
                ScsVariableSaver::StoreScsString(name, index, value, context);
                break;
        case SCS_VALUE_TYPE_dvector:
                ScsVariableSaver::StoreScsVector(name, index, value, context);
                break;
        case SCS_VALUE_TYPE_euler:
                ScsVariableSaver::StoreScsOrientation(name, index, value, context);
                break;
        case SCS_VALUE_TYPE_dplacement:
                ScsVariableSaver::StoreScsPlacement(name, index, value, context);
                break;
        default:
                gameLog(SCS_LOG_TYPE_warning, "TSTelemetryServer: Invalid channel value type!");
                return;
        }
        frameChanged = true;
}

/* Callback for float channels that only exist at times (e.g. during a bus job).
   Must be registered with SCS_TELEMETRY_CHANNEL_FLAG_no_value: the game then
   passes a null value when the channel disappears and the target is reset. */
SCSAPI_VOID optional_float_channel_callback(scs_string_t UNUSED(name), scs_u32_t UNUSED(index), const scs_value_t *value, scs_context_t context)
{
        *static_cast<scs_float_t *>(context) = value ? value->value_float.value : scs_float_t(0.0);
        frameChanged = true;
}

/* The handling of the trailer indexes in channel names is ugly.
   The name is kept in channelNameStorage, the original returned a pointer
   into a destroyed temporary. */
const char *trailer_indexed_channel_name(std::string channel_name, scs_u32_t trailer_index)
{
        channelNameStorage.push_back(channel_name.replace(0, 7, std::string("trailer.") + std::to_string(trailer_index)));
        return channelNameStorage.back().c_str();
}

/* Callback for channels from TSTelemetryServer_channels.txt; context points to the JSON key */
SCSAPI_VOID extra_channel_callback(scs_string_t UNUSED(name), scs_u32_t UNUSED(index), const scs_value_t *value, scs_context_t context)
{
        const std::string *key = static_cast<const std::string *>(context);
        if (value == nullptr)
        {
                telemetryData.extra.erase(*key);
        }
        else
        {
                auto converted = scs_value_to_variant(*value);
                if (converted)
                {
                        telemetryData.extra[*key] = *converted;
                }
        }
        frameChanged = true;
}

/* Directory of this plugin library, with trailing separator */
static std::string plugin_directory()
{
        std::string path;
#ifdef _WIN32
        HMODULE module = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(&plugin_directory), &module))
        {
                char buffer[MAX_PATH];
                DWORD length = GetModuleFileNameA(module, buffer, MAX_PATH);
                path.assign(buffer, length);
        }
#else
        Dl_info info;
        if (dladdr(reinterpret_cast<void *>(&plugin_directory), &info) && info.dli_fname)
        {
                path = info.dli_fname;
        }
#endif
        auto separator = path.find_last_of("\\/");
        return separator == std::string::npos ? std::string() : path.substr(0, separator + 1);
}

/* Registers additional channels listed in TSTelemetryServer_channels.txt.
   Format: one channel per line, "name" or "name index", '#' starts a comment.
   The value type is detected automatically. Results are written to game.log.txt. */
static void register_extra_channels(scs_telemetry_register_for_channel_t registerChannel)
{
        const std::string fileName = plugin_directory() + EXTRA_CHANNELS_FILE;
        std::ifstream file(fileName);
        if (!file)
        {
                return;
        }
        static const std::pair<scs_value_type_t, const char *> types[] = {
                {SCS_VALUE_TYPE_bool, "bool"}, {SCS_VALUE_TYPE_u32, "u32"}, {SCS_VALUE_TYPE_s32, "s32"},
                {SCS_VALUE_TYPE_u64, "u64"}, {SCS_VALUE_TYPE_s64, "s64"}, {SCS_VALUE_TYPE_float, "float"},
                {SCS_VALUE_TYPE_double, "double"}, {SCS_VALUE_TYPE_string, "string"},
                {SCS_VALUE_TYPE_fvector, "fvector"}, {SCS_VALUE_TYPE_dvector, "dvector"},
                {SCS_VALUE_TYPE_euler, "euler"}};
        std::string line;
        int registered = 0;
        while (std::getline(file, line))
        {
                auto hash = line.find('#');
                if (hash != std::string::npos)
                {
                        line.erase(hash);
                }
                std::istringstream fields(line);
                std::string name;
                if (!(fields >> name))
                {
                        continue;
                }
                scs_u32_t index = SCS_U32_NIL;
                std::string indexText;
                if (fields >> indexText)
                {
                        try
                        {
                                index = static_cast<scs_u32_t>(std::stoul(indexText));
                        }
                        catch (const std::exception &)
                        {
                                gameLog(SCS_LOG_TYPE_warning, ("TSTelemetryServer: invalid index in line: " + line).c_str());
                                continue;
                        }
                }
                channelNameStorage.push_back(name);
                const char *channelName = channelNameStorage.back().c_str();
                extraChannelKeys.push_back(index == SCS_U32_NIL ? name : name + "[" + indexText + "]");
                void *context = const_cast<std::string *>(&extraChannelKeys.back());

                std::string message = "TSTelemetryServer: extra channel '" + extraChannelKeys.back() + "' ";
                bool done = false;
                for (const auto &[type, typeName] : types)
                {
                        scs_result_t result = registerChannel(channelName, index, type, SCS_TELEMETRY_CHANNEL_FLAG_none,
                                                              extra_channel_callback, context);
                        if (result == SCS_RESULT_ok)
                        {
                                message += std::string("registered as ") + typeName;
                                ++registered;
                                done = true;
                                break;
                        }
                        if (result == SCS_RESULT_not_found)
                        {
                                message += "not found";
                                done = true;
                                break;
                        }
                        if (result == SCS_RESULT_already_registered)
                        {
                                message += "already registered";
                                done = true;
                                break;
                        }
                }
                if (!done)
                {
                        message += "has an unsupported type";
                }
                gameLog(SCS_LOG_TYPE_message, message.c_str());
        }
        gameLog(SCS_LOG_TYPE_message, ("TSTelemetryServer: " + std::to_string(registered) + " extra channel(s) registered from " + fileName).c_str());
}

#define REGISTER_CHANNEL(name, i, type, context) registerChannel(name, i, type, scs_u32_t(0), channel_wrapper, context)
SCSAPI_VOID register_channels(scs_telemetry_register_for_channel_t registerChannel)
{
        /* General channels */
        REGISTER_CHANNEL(SCS_TELEMETRY_CHANNEL_game_time, SCS_U32_NIL, SCS_VALUE_TYPE_u32, &telemetryData.gameTime);
        REGISTER_CHANNEL(SCS_TELEMETRY_CHANNEL_local_scale, SCS_U32_NIL, SCS_VALUE_TYPE_double, &telemetryData.localScale);
        REGISTER_CHANNEL(SCS_TELEMETRY_CHANNEL_multiplayer_time_offset, SCS_U32_NIL, SCS_VALUE_TYPE_s32, &telemetryData.multiplayerTimeOffset);
        REGISTER_CHANNEL(SCS_TELEMETRY_CHANNEL_next_rest_stop, SCS_U32_NIL, SCS_VALUE_TYPE_s32, &telemetryData.restStop);
        /* SDK 1.16 (ETS2 1.61+ / ATS); registration fails silently on older games */
        REGISTER_CHANNEL(SCS_TELEMETRY_CHANNEL_next_mandatory_break, SCS_U32_NIL, SCS_VALUE_TYPE_s32, &telemetryData.mandatoryBreak);

        /* Non-indexed truck channels */
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_world_placement, SCS_U32_NIL, SCS_VALUE_TYPE_dplacement, &telemetryData.truck.worldPlacement);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_local_linear_velocity, SCS_U32_NIL, SCS_VALUE_TYPE_dvector,
                         &telemetryData.truck.localLinearVelocity);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_local_linear_acceleration, SCS_U32_NIL, SCS_VALUE_TYPE_dvector,
                         &telemetryData.truck.localLinearAcceleration);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_local_angular_acceleration, SCS_U32_NIL, SCS_VALUE_TYPE_dvector,
                         &telemetryData.truck.localAngularAcceleration);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_local_angular_velocity, SCS_U32_NIL, SCS_VALUE_TYPE_dvector,
                         &telemetryData.truck.localAngularVelocity);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_cabin_offset, SCS_U32_NIL, SCS_VALUE_TYPE_dplacement,
                         &telemetryData.truck.cabin.offset);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_cabin_angular_acceleration, SCS_U32_NIL, SCS_VALUE_TYPE_dvector,
                         &telemetryData.truck.cabin.angularAcceleration);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_cabin_angular_velocity, SCS_U32_NIL, SCS_VALUE_TYPE_dvector,
                         &telemetryData.truck.cabin.angularVelocity);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_head_offset, SCS_U32_NIL, SCS_VALUE_TYPE_dplacement,
                         &telemetryData.truck.headOffset);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_speed, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.speed);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_engine_rpm, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.engine.rpm);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_engine_gear, SCS_U32_NIL, SCS_VALUE_TYPE_s32,
                         &telemetryData.truck.engine.gear);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_engine_enabled, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.engine.enabled);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_displayed_gear, SCS_U32_NIL, SCS_VALUE_TYPE_s32,
                         &telemetryData.truck.displayedGear);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_input_steering, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.input.steering);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_input_brake, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.input.brake);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_input_clutch, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.input.clutch);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_effective_steering, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.effective.steering);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_effective_brake, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.effective.brake);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_effective_clutch, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.effective.clutch);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_cruise_control, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.cruiseControl);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_parking_brake, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.brake.parking);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_motor_brake, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.brake.motor);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_retarder_level, SCS_U32_NIL, SCS_VALUE_TYPE_u32,
                         &telemetryData.truck.brake.retarder);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_brake_air_pressure, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.brake.airPressure);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_brake_air_pressure_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.brake.airPressureWarning);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_brake_air_pressure_emergency, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.brake.airPressureEmergency);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_brake_temperature, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.brake.temperature);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_fuel, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.fuel.amount);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_fuel_average_consumption, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.fuel.averageConsumption);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_fuel_range, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.fuel.range);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_fuel_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.fuel.warning);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_adblue, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.adblue.amount);
        /* Not supported by the latest game version (yet) */
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_adblue_average_consumption, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.adblue.averageConsumption);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_adblue_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.adblue.warning);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_oil_pressure, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.oil.pressure);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_oil_temperature, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.oil.temperature);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_oil_pressure_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.oil.pressureWarning);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_water_temperature, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.waterTemperature);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_water_temperature_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.waterTemperatureWarning);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_battery_voltage, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.batteryVoltage);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_battery_voltage_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.batteryVoltageWarning);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_electric_enabled, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.electricEnabled);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_lblinker, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.leftBlinker);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_rblinker, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.rightBlinker);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_hazard_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.hazardWarning);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_light_lblinker, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.light.leftBlinker);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_light_rblinker, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.light.rightBlinker);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_light_parking, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.light.parking);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_light_low_beam, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.light.lowBeam);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_light_high_beam, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.light.highBeam);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_light_aux_front, SCS_U32_NIL, SCS_VALUE_TYPE_u32,
                         &telemetryData.truck.light.auxFront);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_light_aux_roof, SCS_U32_NIL, SCS_VALUE_TYPE_u32,
                         &telemetryData.truck.light.auxRoof);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_light_beacon, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.light.beacon);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_light_brake, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.light.brake);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_light_reverse, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.light.reverse);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wipers, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.wipers);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_dashboard_backlight, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.dashboardBacklight);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_differential_lock, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.differentialLock);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_lift_axle, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.liftAxle);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_lift_axle_indicator, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.liftAxleIndicator);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_trailer_lift_axle, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.trailerLiftAxle);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_trailer_lift_axle_indicator, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                         &telemetryData.truck.trailerLiftAxleIndicator);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wear_cabin, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.wear.cabin);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wear_chassis, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.wear.chassis);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wear_engine, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.wear.engine);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wear_transmission, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.wear.transmission);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wear_wheels, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.wear.wheels);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_odometer, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.odometer);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_navigation_distance, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.navigation.distance);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_navigation_speed_limit, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.navigation.speed_limit);
        REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_navigation_time, SCS_U32_NIL, SCS_VALUE_TYPE_double,
                         &telemetryData.truck.navigation.time);

        /* Indexed truck channels */
        /* Wheels */
        for (scs_u32_t j = 0; j < MAX_WHEEL_COUNT; ++j)
        {
                REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wheel_susp_deflection, j, SCS_VALUE_TYPE_double,
                                 &telemetryData.truck.wheels[j].suspensionDeflection);
                REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wheel_rotation, j, SCS_VALUE_TYPE_double,
                                 &telemetryData.truck.wheels[j].rotation);
                REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wheel_velocity, j, SCS_VALUE_TYPE_double,
                                 &telemetryData.truck.wheels[j].velocity);
                REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wheel_steering, j, SCS_VALUE_TYPE_double,
                                 &telemetryData.truck.wheels[j].steering);
                REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wheel_lift, j, SCS_VALUE_TYPE_double,
                                 &telemetryData.truck.wheels[j].lift);
                REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wheel_lift_offset, j, SCS_VALUE_TYPE_double,
                                 &telemetryData.truck.wheels[j].liftOffset);
                REGISTER_CHANNEL(SCS_TELEMETRY_TRUCK_CHANNEL_wheel_on_ground, j, SCS_VALUE_TYPE_bool,
                                 &telemetryData.truck.wheels[j].isOnGround);
        }
        /* Trailer channels */
        for (scs_u32_t i = 0; i < MAX_TRAILERS; ++i)
        {
                /* Non-indexed */
                REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_connected, i),
                                 SCS_U32_NIL, SCS_VALUE_TYPE_bool, &telemetryData.trailer[i].connected);
                REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_cargo_damage, i),
                                 SCS_U32_NIL, SCS_VALUE_TYPE_double, &telemetryData.trailer[i].cargoDamage);
                REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_world_placement, i),
                                 SCS_U32_NIL, SCS_VALUE_TYPE_dplacement, &telemetryData.trailer[i].worldPlacement);
                REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_local_linear_velocity, i),
                                 SCS_U32_NIL, SCS_VALUE_TYPE_dvector, &telemetryData.trailer[i].localLinearVelocity);
                REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_local_linear_acceleration, i),
                                 SCS_U32_NIL, SCS_VALUE_TYPE_dvector, &telemetryData.trailer[i].localLinearAcceleration);
                REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_local_angular_acceleration, i),
                                 SCS_U32_NIL, SCS_VALUE_TYPE_dvector, &telemetryData.trailer[i].localAngularAcceleration);
                REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_wear_body, i),
                                 SCS_U32_NIL, SCS_VALUE_TYPE_double, &telemetryData.trailer[i].wear.body);
                REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_wear_chassis, i),
                                 SCS_U32_NIL, SCS_VALUE_TYPE_double, &telemetryData.trailer[i].wear.chassis);
                REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_wear_wheels, i),
                                 SCS_U32_NIL, SCS_VALUE_TYPE_double, &telemetryData.trailer[i].wear.wheels);

                /* Indexed(what?!) */
                /* Wheels */
                for (scs_u32_t j = 0; j < MAX_WHEEL_COUNT; ++j)
                {
                        REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_wheel_susp_deflection, i),
                                         j, SCS_VALUE_TYPE_double, &telemetryData.trailer[i].wheels[j].suspensionDeflection);
                        REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_wheel_rotation, i),
                                         j, SCS_VALUE_TYPE_double, &telemetryData.trailer[i].wheels[j].rotation);
                        REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_wheel_velocity, i),
                                         j, SCS_VALUE_TYPE_double, &telemetryData.trailer[i].wheels[j].velocity);
                        REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_wheel_steering, i),
                                         j, SCS_VALUE_TYPE_double, &telemetryData.trailer[i].wheels[j].steering);
                        REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_wheel_lift, i),
                                         j, SCS_VALUE_TYPE_double, &telemetryData.trailer[i].wheels[j].lift);
                        REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_wheel_lift_offset, i),
                                         j, SCS_VALUE_TYPE_double, &telemetryData.trailer[i].wheels[j].liftOffset);
                        REGISTER_CHANNEL(trailer_indexed_channel_name(SCS_TELEMETRY_TRAILER_CHANNEL_wheel_on_ground, i),
                                         j, SCS_VALUE_TYPE_bool, &telemetryData.trailer[i].wheels[j].isOnGround);
                }
        }

        /* Job channels */
        REGISTER_CHANNEL(SCS_TELEMETRY_JOB_CHANNEL_cargo_damage, SCS_U32_NIL, SCS_VALUE_TYPE_float,
                         &telemetryData.job.cargoDamage);
        /* SDK 1.17 (ETS2 1.61+); registration fails silently on older games and ATS */
        registerChannel(SCS_TELEMETRY_BUS_JOB_CHANNEL_average_satisfaction, SCS_U32_NIL, SCS_VALUE_TYPE_float,
                        SCS_TELEMETRY_CHANNEL_FLAG_no_value, optional_float_channel_callback,
                        &telemetryData.busJob.averageSatisfaction);
}

SCSAPI_RESULT scs_telemetry_init(const scs_u32_t version, const scs_telemetry_init_params_t *const params)
{
        if (version != SCS_TELEMETRY_VERSION_1_01)
                return SCS_RESULT_unsupported;
        const scs_telemetry_init_params_v101_t *const version_params = static_cast<const scs_telemetry_init_params_v101_t *>(params);
        gameLog = version_params->common.log;
        auto registerChannel = version_params->register_for_channel;
        auto registerEvent = version_params->register_for_event;
        scs_u32_t minSupportedVersion = scs_u32_t(0);

        if (strcmp(version_params->common.game_id, SCS_GAME_ID_EUT2) == 0)
                minSupportedVersion = SCS_TELEMETRY_EUT2_GAME_VERSION_1_18;
        else if (strcmp(version_params->common.game_id, SCS_GAME_ID_ATS) == 0)
                minSupportedVersion = SCS_TELEMETRY_ATS_GAME_VERSION_1_05;
        else
        {
                gameLog(SCS_LOG_TYPE_error, "TSTelemetryServer: Unsupported game!");
                return SCS_RESULT_unsupported;
        }
        if (minSupportedVersion > version_params->common.game_version)
        {
                gameLog(SCS_LOG_TYPE_error, "TSTelemetryServer: Game is too old!");
                return SCS_RESULT_unsupported;
        }
        gameLog(SCS_LOG_TYPE_message, "TSTelemetryServer: Game check complete, registering channels and starting JSON server...");

        serializer = new JsonTelemetrySerializer;

        const auto eventRegistration = (registerEvent(SCS_TELEMETRY_EVENT_configuration, telemetry_configuration, NULL) == SCS_RESULT_ok) &&
                                       (registerEvent(SCS_TELEMETRY_EVENT_paused, telemetry_pause, NULL) == SCS_RESULT_ok) &&
                                       (registerEvent(SCS_TELEMETRY_EVENT_started, telemetry_pause, NULL) == SCS_RESULT_ok) &&
                                       (registerEvent(SCS_TELEMETRY_EVENT_frame_start, telemetry_frame_start, NULL) == SCS_RESULT_ok) &&
                                       (registerEvent(SCS_TELEMETRY_EVENT_frame_end, telemetry_frame_end, NULL) == SCS_RESULT_ok) && 
                                       (registerEvent(SCS_TELEMETRY_EVENT_gameplay,telemetry_gameplay,NULL) == SCS_RESULT_ok);
        if (!eventRegistration)
        {
                gameLog(SCS_LOG_TYPE_error, "TSTelemetryServer: Unable to register events!");
                return SCS_RESULT_generic_error;
        }
        gameLog(SCS_LOG_TYPE_message, "TSTelemetryServer: Registered events!");

        register_channels(registerChannel);
        gameLog(SCS_LOG_TYPE_message, "TSTelemetryServer: Registered channels!");
        register_extra_channels(registerChannel);

        try
        {
                networkThread = NetworkHandler::GetEventThread(&eventQueue);
        }
        catch (std::exception &e)
        {
                std::string error = "TSTelemetryServer: ";
                error.append(e.what());
                gameLog(SCS_LOG_TYPE_error, error.c_str());
                return SCS_RESULT_generic_error;
        }
        gameLog(SCS_LOG_TYPE_message, "TSTelemetryServer: Plugin init complete!");
        return SCS_RESULT_ok;
}

inline void shutdown()
{
        if (networkThread != nullptr)
        {
                /* The destructor of jthread does the stop request and joins the thread automatically, don't do that twice */
                delete networkThread;
                networkThread = nullptr;
                NetworkHandler::Cleanup();
                if (serializer != nullptr)
                {
                        delete serializer;
                        serializer = nullptr;
                }
                gameLog(SCS_LOG_TYPE_message, "TSTelemetryServer: Cleanup successful!");
        }
}

/* The game calls this before unloading the plugin; all cleanup happens here */
SCSAPI_VOID scs_telemetry_shutdown()
{
        shutdown();
}

/*
 * No cleanup in DllMain / the library destructor anymore: the original joined the
 * network thread and called the game's log function from there. During process exit
 * the thread is already gone and the game's logger may be destroyed, and joining a
 * thread under the Windows loader lock can deadlock. This crashed the game on exit.
 */
#ifdef _WIN32
BOOL APIENTRY DllMain(HMODULE UNUSED(module), DWORD UNUSED(reason_for_call), LPVOID UNUSED(reserved))
{
        return true;
}
#endif
