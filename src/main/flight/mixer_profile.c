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

#include <stdbool.h>
#include <stdint.h>

#include "platform.h"

#if ENABLE_MIXER_PROFILE

#include "common/maths.h"
#include "common/utils.h"

#include "config/config.h"
#include "config/feature.h"

#include "fc/rc_modes.h"
#include "fc/runtime_config.h"

#include "flight/failsafe.h"
#include "flight/mixer.h"
#include "flight/pid.h"
#include "flight/servos.h"

#include "io/beeper.h"

#include "pg/pg.h"
#include "pg/pg_ids.h"

#include "scheduler/scheduler.h"

#include "mixer_profile.h"

PG_REGISTER_WITH_RESET_TEMPLATE(mixerProfileConfig_t, mixerProfileConfig, PG_MIXER_PROFILE_CONFIG, 0);

PG_RESET_TEMPLATE(mixerProfileConfig_t, mixerProfileConfig,
    .profile2Platform = MIXER_PLATFORM_MULTIROTOR,
    .pidProfileLinking = false,
    .motorStop = { MIXER_PROFILE_MOTOR_STOP_FEATURE, MIXER_PROFILE_MOTOR_STOP_FEATURE },
);

PG_REGISTER_ARRAY(motorMixer_t, MAX_SUPPORTED_MOTORS, customMotorMixer2, PG_MOTOR_MIXER_2, 0);
PG_REGISTER_ARRAY(servoMixer_t, MAX_SERVO_RULES, customServoMixers2, PG_SERVO_MIXER_2, 0);

static bool profilesEnabled;
static uint8_t activeProfile;
static uint8_t motorCount;
static uint8_t servoOutputCount;
static bool transitionActive;

mixerMotorKind_e mixerProfileClassifyMotor(float throttle, float *transitionSpeed)
{
    *transitionSpeed = 0.0f;

    if (throttle > 0.0f) {
        return MIXER_MOTOR_NORMAL;
    }
    if (throttle <= MIXER_THROTTLE_TRANSITION_HIGH && throttle >= MIXER_THROTTLE_TRANSITION_LOW) {
        *transitionSpeed = constrainf(-throttle - 1.0f, 0.0f, 1.0f);
        return MIXER_MOTOR_TRANSITION;
    }
    return MIXER_MOTOR_STOPPED;
}

const motorMixer_t *mixerProfileMotorMixer(uint8_t profileIndex)
{
    return profileIndex == 0 ? customMotorMixer(0) : customMotorMixer2(0);
}

motorMixer_t *mixerProfileMotorMixerMutable(uint8_t profileIndex)
{
    return profileIndex == 0 ? customMotorMixerMutable(0) : customMotorMixer2Mutable(0);
}

const servoMixer_t *mixerProfileServoMixer(uint8_t profileIndex)
{
    return profileIndex == 0 ? customServoMixers(0) : customServoMixers2(0);
}

servoMixer_t *mixerProfileServoMixerMutable(uint8_t profileIndex)
{
    return profileIndex == 0 ? customServoMixersMutable(0) : customServoMixers2Mutable(0);
}

mixerMode_e mixerProfileMixerMode(uint8_t profileIndex)
{
    if (profileIndex == 0) {
        return mixerConfig()->mixerMode;
    }
    return mixerProfileConfig()->profile2Platform == MIXER_PLATFORM_AIRPLANE ? MIXER_CUSTOM_AIRPLANE : MIXER_CUSTOM;
}

uint8_t mixerProfileMotorRuleCount(uint8_t profileIndex)
{
    const motorMixer_t *rules = mixerProfileMotorMixer(profileIndex);
    uint8_t count = 0;
    while (count < MAX_SUPPORTED_MOTORS && rules[count].throttle != 0.0f) {
        count++;
    }
    return count;
}

uint8_t mixerProfileServoRuleCount(uint8_t profileIndex)
{
    const servoMixer_t *rules = mixerProfileServoMixer(profileIndex);
    uint8_t count = 0;
    while (count < MAX_SERVO_RULES && rules[count].rate != 0) {
        count++;
    }
    return count;
}

static bool isProfileModeSupported(mixerMode_e mode)
{
    // Only the custom mixers have rules that the user can change for each
    // profile. The tricopter mixer is not supported: use a custom mixer and a
    // servo rule for the tail servo.
    return mode == MIXER_CUSTOM || mode == MIXER_CUSTOM_AIRPLANE;
}

bool mixerProfileIsConfigured(void)
{
    return isProfileModeSupported(mixerProfileMixerMode(0))
        && mixerProfileMotorRuleCount(1) > 0
        && !featureIsEnabled(FEATURE_3D);
}

void mixerProfileInit(void)
{
    activeProfile = 0;
    transitionActive = false;

    // The mixer configuration takes effect after a reboot, so calculate it one time.
    profilesEnabled = mixerProfileIsConfigured();

    // The motor outputs are initialised one time for the larger of the two
    // profiles. A profile with fewer rules stops the motors that it does not use.
    motorCount = MAX(mixerProfileMotorRuleCount(0), mixerProfileMotorRuleCount(1));

    // Servo number N is servo output N in both profiles.
    servoOutputCount = 0;
    for (uint8_t profile = 0; profile < MIXER_PROFILE_COUNT; profile++) {
        const servoMixer_t *rules = mixerProfileServoMixer(profile);
        const uint8_t ruleCount = mixerProfileServoRuleCount(profile);
        for (uint8_t i = 0; i < ruleCount; i++) {
            if (rules[i].targetChannel < MAX_SUPPORTED_SERVOS) {
                servoOutputCount = MAX(servoOutputCount, rules[i].targetChannel + 1);
            }
        }
    }
    if (featureIsEnabled(FEATURE_SERVO_TILT)) {
        servoOutputCount = MAX(servoOutputCount, SERVO_GIMBAL_ROLL + 1);
    }
}

bool mixerProfileIsEnabled(void)
{
    return profilesEnabled;
}

uint8_t mixerProfileActive(void)
{
    return activeProfile;
}

uint8_t mixerProfileMotorCount(void)
{
    return motorCount;
}

uint8_t mixerProfileServoOutputCount(void)
{
    return servoOutputCount;
}

bool mixerProfileHasServoRules(void)
{
    return mixerProfileServoRuleCount(0) > 0 || mixerProfileServoRuleCount(1) > 0;
}

bool mixerProfileHasAirplane(void)
{
    return mixerModeIsFixedWing(mixerProfileMixerMode(0)) || mixerModeIsFixedWing(mixerProfileMixerMode(1));
}

bool mixerProfileIsMotorStopEnabled(void)
{
    switch (mixerProfileConfig()->motorStop[activeProfile]) {
    case MIXER_PROFILE_MOTOR_STOP_OFF:
        return false;
    case MIXER_PROFILE_MOTOR_STOP_ON:
        return true;
    default:
        return featureIsEnabled(FEATURE_MOTOR_STOP);
    }
}

bool mixerProfileIsTransitionActive(void)
{
    return transitionActive;
}

// The autopilot and the failsafe own the aircraft. Do not change the mixer
// below them. This is the same as INAV, which blocks the switch during navigation.
static bool isNavigationActive(void)
{
    return FLIGHT_MODE(GPS_RESCUE_MODE | AUTOPILOT_MODE | ALT_HOLD_MODE | POS_HOLD_MODE | LAUNCH_MODE)
        || failsafeIsActive();
}

static void switchToProfile(uint8_t profileIndex)
{
    // The switch takes longer than a normal task run
    schedulerIgnoreTaskExecTime();

    activeProfile = profileIndex;

    mixerApplyProfile();
    servosApplyProfile();

    if (mixerProfileConfig()->pidProfileLinking && profileIndex < PID_PROFILE_COUNT) {
        // changePidProfile() also gives the confirmation beeps
        changePidProfile(profileIndex);
    } else {
        beeperConfirmationBeeps(profileIndex + 1);
    }

    // The I-term was accumulated for the other airframe
    pidResetIterm();
}

void mixerProfileUpdate(void)
{
    if (!profilesEnabled) {
        transitionActive = false;
        return;
    }

    const bool navigationActive = isNavigationActive();

    transitionActive = IS_RC_MODE_ACTIVE(BOXMIXERTRANSITION) && !navigationActive;

    const uint8_t requestedProfile = IS_RC_MODE_ACTIVE(BOXMIXERPROFILE2) ? 1 : 0;
    if (requestedProfile != activeProfile && !navigationActive) {
        switchToProfile(requestedProfile);
    }
}

#endif // ENABLE_MIXER_PROFILE
