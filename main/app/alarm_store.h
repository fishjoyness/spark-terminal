#pragma once

#include "app/alarm_model.h"

namespace spark::app {

class AlarmStore {
public:
    bool load(AlarmModel& model) const;
    bool save(const AlarmModel& model) const;
};

}  // namespace spark::app
