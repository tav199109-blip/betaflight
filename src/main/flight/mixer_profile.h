/*
 * This file is part of Betaflight.
 *
 * Betaflight is free software. You can redistribute this software
 * and/or modify this software under the terms of the GNU General
 * Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later
 * version.
 *
 * Betaflight is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this software.
 *
 * If not, see <http://www.gnu.org/licenses/>.
 */

/*
 * Mixer profiles (VTOL support).
 *
 * Two complete mixer configurations. Each one has a platform type
 * (multirotor or airplane), motor mixer rules (mmix) and servo mixer
 * rules (smix). The MIXER PROFILE 2 mode selects profile 2 in flight.
 * The MIXER TRANSITION mode spins transition motors and drives the
 * "mixer transition" servo input. The behaviour follows the mixer
 * profiles of INAV.
 *
 * Profile 1 uses the legacy settings: the "mixer" setting and the
 * customMotorMixer and customServoMixers parameter groups. Profile 2
 * has its own parameter groups.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "platform.h"

#if ENABLE_MIXER_PROFILE

#include "pg/pg.h"

#include "flight/mixer.h"
#include "flight/servos.h"

#define MIXER_PROFILE_COUNT 2

// Motor rule throttle values, the same encoding as INAV:
//  0.0 < throttle <= 1.0      normal motor
//  -2.0 <= throttle <= -1.05  transition motor. It spins at abs(throttle) - 1
//                             while MIXER TRANSITION is active, else it stops.
//  other negative values      stopped motor (place holder, use -1.0)
//  0.0                        end of the rule list
#define MIXER_THROTTLE_TRANSITION_HIGH  (-1.05f)
#define MIXER_THROTTLE_TRANSITION_LOW   (-2.0f)
#define MIXER_THROTTLE_PLACEHOLDER      (-1.0f)

typedef enum {
    MIXER_PLATFORM_MULTIROTOR = 0,
    MIXER_PLATFORM_AIRPLANE,
    MIXER_PLATFORM_COUNT
} mixerPlatform_e;

typedef enum {
    MIXER_PROFILE_MOTOR_STOP_FEATURE = 0,   // use the MOTOR_STOP feature
    MIXER_PROFILE_MOTOR_STOP_OFF,
    MIXER_PROFILE_MOTOR_STOP_ON,
    MIXER_PROFILE_MOTOR_STOP_COUNT
} mixerProfileMotorStop_e;

typedef enum {
    MIXER_MOTOR_NORMAL = 0,
    MIXER_MOTOR_STOPPED,
    MIXER_MOTOR_TRANSITION
} mixerMotorKind_e;

typedef struct mixerProfileConfig_s {
    uint8_t profile2Platform;       // mixerPlatform_e of mixer profile 2 (profile 1 uses the "mixer" setting)
    uint8_t pidProfileLinking;      // ON: mixer profile N selects PID profile N
    uint8_t motorStop[MIXER_PROFILE_COUNT]; // mixerProfileMotorStop_e for each profile
} mixerProfileConfig_t;

PG_DECLARE(mixerProfileConfig_t, mixerProfileConfig);
PG_DECLARE_ARRAY(motorMixer_t, MAX_SUPPORTED_MOTORS, customMotorMixer2);
PG_DECLARE_ARRAY(servoMixer_t, MAX_SERVO_RULES, customServoMixers2);

mixerMotorKind_e mixerProfileClassifyMotor(float throttle, float *transitionSpeed);

const motorMixer_t *mixerProfileMotorMixer(uint8_t profileIndex);
motorMixer_t *mixerProfileMotorMixerMutable(uint8_t profileIndex);
const servoMixer_t *mixerProfileServoMixer(uint8_t profileIndex);
servoMixer_t *mixerProfileServoMixerMutable(uint8_t profileIndex);
mixerMode_e mixerProfileMixerMode(uint8_t profileIndex);
uint8_t mixerProfileMotorRuleCount(uint8_t profileIndex);
uint8_t mixerProfileServoRuleCount(uint8_t profileIndex);

bool mixerProfileIsConfigured(void);
void mixerProfileInit(void);
bool mixerProfileIsEnabled(void);
uint8_t mixerProfileActive(void);
uint8_t mixerProfileMotorCount(void);
uint8_t mixerProfileServoOutputCount(void);
bool mixerProfileHasServoRules(void);
bool mixerProfileHasAirplane(void);
bool mixerProfileIsMotorStopEnabled(void);
bool mixerProfileIsTransitionActive(void);
void mixerProfileUpdate(void);

#endif // ENABLE_MIXER_PROFILE
