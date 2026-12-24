/**
 * @file      control_actions_fixture.h
 * @brief     The site drainage model with a pump, an orifice and a weir under rules, and the API
 *            calls and the rule a run of it gets on the way.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CONTROL_ACTIONS_FIXTURE_H
#define CONTROL_ACTIONS_FIXTURE_H

#include "scenario_fixture.h"

#include <openswmm/engine/openswmm_controls.h>
#include <openswmm/engine/openswmm_links.h>

namespace control_actions_fixture
{

/// Four hours of the model with PUMP1, OR2 and W1 beside its conduits. OR2-THROTTLE and PUMP1-ON
/// act at 01:45 and 02:15; with @p modulated, W1-GATE follows a time series and is recorded.
inline QVector<scenario_fixture::Edit> controls(bool modulated)
{
    return {
        {QStringLiteral("^END_DATE\\s+\\S+"), QStringLiteral("END_DATE 01/01/1998")},
        {QStringLiteral("^END_TIME\\s+\\S+"),
         QStringLiteral("END_TIME 04:00:00\nRECORD_MODULATED_CONTROLS %1")
             .arg(modulated ? QStringLiteral("YES") : QStringLiteral("NO"))},
        {QStringLiteral("^VARIABLE_STEP\\s+\\S+"), QStringLiteral("VARIABLE_STEP 0")},
        {QStringLiteral("^\\[TIMESERIES\\]\\n"),
         QStringLiteral(
             "[PUMPS]\nPUMP1 J8 J9 PC1 OFF 0 0\n\n"
             "[ORIFICES]\nOR2 J5 J6 SIDE 0 0.65 NO 0\n\n"
             "[WEIRS]\nW1 J7 J6 TRANSVERSE 0 3.33 NO 0 0 NO\n\n"
             "[XSECTIONS]\nOR2 RECT_CLOSED 1 1 0 0\nW1 RECT_OPEN 1 2 0 0\n\n"
             "[CURVES]\nPC1 PUMP2 0 0\nPC1 1 1\nPC1 4 3\n\n"
             "[CONTROLS]\n"
             "RULE OR2-THROTTLE\nIF SIMULATION TIME >= 1.75\nTHEN ORIFICE OR2 SETTING = 0.5\n\n"
             "RULE PUMP1-ON\nIF SIMULATION TIME >= 2.25\nTHEN PUMP PUMP1 STATUS = ON\n\n"
             "RULE W1-GATE\nIF SIMULATION TIME >= 1\nTHEN WEIR W1 SETTING = TIMESERIES GATE\n\n"
             "[TIMESERIES]\nGATE 0 1\nGATE 1 1\nGATE 4 0.4\n")},
    };
}

/// What someone driving the run through the API does: closes W1 at 01:30, adds NIGHT-THROTTLE at
/// 01:50 (it acts from 03:00) and sets OR2 at 02:20.
inline void drive(SWMM_Engine e, double elapsedDays)
{
    const auto at = [elapsedDays](int h, int m) {
        // Steps are 5 s: the first one that reaches the minute.
        const double s = elapsedDays * 86400.0 - (h * 3600.0 + m * 60.0);
        return s > -0.5 && s < 4.5;
    };
    const auto link = [e](const char *id) { return swmm_link_index(e, id); };
    if (at(1, 30))
        swmm_control_set_link_status(e, link("W1"), 0);
    if (at(1, 50))
        swmm_control_add_rule(e, "RULE NIGHT-THROTTLE\nIF SIMULATION TIME >= 3\n"
                                 "THEN ORIFICE OR2 SETTING = 0.3\nPRIORITY 5\n");
    if (at(2, 20))
        swmm_link_set_target_setting(e, link("OR2"), 0.4);
}

} // namespace control_actions_fixture

#endif // CONTROL_ACTIONS_FIXTURE_H
