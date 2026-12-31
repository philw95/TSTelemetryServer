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

#ifndef TELEMETRY_H
#define TELEMETRY_H
#include "scs_sdk/scssdk.h"
#include "scs_sdk/common/scssdk_telemetry_common_configs.h"
#include "telemetry_trailer.h"
#include "telemetry_truck.h"
#include "telemetry_job.h"
#include <unordered_map>
#include <map>
#include <string>
#include <variant>

#define MAX_TRAILERS SCS_TELEMETRY_trailers_count

#define GAMEPLAY_ATTR_VARIANT std::variant<std::string,scs_float_t,scs_double_t,scs_s32_t,scs_s64_t,scs_u32_t,scs_u64_t,bool>

/* Generic attribute storage, used for configurations without a dedicated
   structure (e.g. bus_job, car_job) and for extra channels */
typedef std::map<std::string, GAMEPLAY_ATTR_VARIANT> TelemetryAttributeMap;

struct TelemetryFrame{
        scs_u32_t gameTime = scs_u32_t(0);
        scs_double_t localScale = scs_double_t(0.0);
        scs_s32_t multiplayerTimeOffset = scs_s32_t(0);
        scs_s32_t restStop = scs_s32_t(0);
        /* SDK 1.16: time until the next mandatory break in in-game minutes (ETS2 1.60+/ATS) */
        scs_s32_t mandatoryBreak = scs_s32_t(0);
        bool paused = true;
        TelemetryTruck truck = {};
        TelemetryTrailer trailer[MAX_TRAILERS] = {};
        TelemetryJob job = {};
        TelemetryBusJob busJob = {};
        /* All configurations not handled above, keyed by configuration id
           (e.g. "bus_job", "car_job"). Attribute names with an index are
           stored as "name[index]". */
        std::map<std::string, TelemetryAttributeMap> configs = {};
        /* Channels registered through TSTelemetryServer_channels.txt */
        TelemetryAttributeMap extra = {};
};
struct TelemetryGameplayEvent{
        std::string eventType;
        std::unordered_map<std::string, GAMEPLAY_ATTR_VARIANT> attributes;
};

template <typename T>
struct TelemetryPayload{
        std::string payloadType;
        T* payload;
};
#endif
