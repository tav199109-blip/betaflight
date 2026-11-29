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

#include <stdint.h>
#include <string.h>

extern "C" {
    #include "platform.h"

    #include "config/config.h"
    #include "config/feature.h"
    #include "fc/rc_modes.h"
    #include "fc/runtime_config.h"
    #include "flight/failsafe.h"
    #include "flight/mixer.h"
    #include "flight/mixer_profile.h"
    #include "flight/servos.h"
    #include "pg/pg.h"
    #include "pg/pg_ids.h"

    PG_REGISTER_WITH_RESET_FN(mixerConfig_t, mixerConfig, PG_MIXER_CONFIG, 2);
    void pgResetFn_mixerConfig(mixerConfig_t *config) { memset(config, 0, sizeof(*config)); config->mixerMode = MIXER_QUADX; }
    PG_REGISTER_ARRAY(motorMixer_t, MAX_SUPPORTED_MOTORS, customMotorMixer, PG_MOTOR_MIXER, 0);
    PG_REGISTER_ARRAY(servoMixer_t, MAX_SERVO_RULES, customServoMixers, PG_SERVO_MIXER, 0);

    uint16_t flightModeFlags = 0;

    // test-controlled environment
    uint32_t testFeatures = 0;
    bool testBoxProfile2 = false;
    bool testBoxTransition = false;
    bool testFailsafeActive = false;
    int mixerApplyCount = 0;
    int servosApplyCount = 0;
    int pidResetCount = 0;
    int changePidProfileIndex = -1;
    int beepCount = -1;

    bool featureIsEnabled(uint32_t mask) { return testFeatures & mask; }
    bool IS_RC_MODE_ACTIVE(boxId_e boxId)
    {
        return (boxId == BOXMIXERPROFILE2 && testBoxProfile2) || (boxId == BOXMIXERTRANSITION && testBoxTransition);
    }
    bool failsafeIsActive(void) { return testFailsafeActive; }
    bool mixerModeIsFixedWing(mixerMode_e mode) { return mode == MIXER_CUSTOM_AIRPLANE || mode == MIXER_AIRPLANE || mode == MIXER_FLYING_WING; }
    void mixerApplyProfile(void) { mixerApplyCount++; }
    void servosApplyProfile(void) { servosApplyCount++; }
    void pidResetIterm(void) { pidResetCount++; }
    void changePidProfile(uint8_t index) { changePidProfileIndex = index; }
    void beeperConfirmationBeeps(uint8_t beepCount_) { beepCount = beepCount_; }
    void schedulerIgnoreTaskExecTime(void) { }
}

#include "gtest/gtest.h"

static void resetAll(void)
{
    pgResetAll();
    testFeatures = 0;
    testBoxProfile2 = false;
    testBoxTransition = false;
    testFailsafeActive = false;
    flightModeFlags = 0;
    mixerApplyCount = 0;
    servosApplyCount = 0;
    pidResetCount = 0;
    changePidProfileIndex = -1;
    beepCount = -1;
}

// A tilt-rotor tricopter VTOL:
// profile 1 airplane with two motors, profile 2 multirotor with three motors
static void configureVtol(void)
{
    mixerConfigMutable()->mixerMode = MIXER_CUSTOM_AIRPLANE;
    *customMotorMixerMutable(0) = { 1.0f, 0.0f, 0.0f, 0.0f };
    *customMotorMixerMutable(1) = { 1.0f, 0.0f, 0.0f, 0.0f };
    *customServoMixersMutable(0) = { 4, INPUT_STABILIZED_ROLL, 100, 0, 0, 100, 0 };

    mixerProfileConfigMutable()->profile2Platform = MIXER_PLATFORM_MULTIROTOR;
    *customMotorMixer2Mutable(0) = { 1.0f, -1.0f, -0.66f, 0.0f };
    *customMotorMixer2Mutable(1) = { 1.0f, 1.0f, -0.66f, 0.0f };
    *customMotorMixer2Mutable(2) = { 1.0f, 0.0f, 1.33f, 0.0f };
    *customServoMixers2Mutable(0) = { 5, INPUT_STABILIZED_YAW, 100, 0, 0, 100, 0 };
    *customServoMixers2Mutable(1) = { 6, INPUT_MIXER_TRANSITION, 45, 150, 0, 100, 0 };
}

TEST(MixerProfileTest, ClassifyMotor)
{
    float speed;

    EXPECT_EQ(MIXER_MOTOR_NORMAL, mixerProfileClassifyMotor(1.0f, &speed));
    EXPECT_FLOAT_EQ(0.0f, speed);
    EXPECT_EQ(MIXER_MOTOR_NORMAL, mixerProfileClassifyMotor(0.5f, &speed));

    EXPECT_EQ(MIXER_MOTOR_STOPPED, mixerProfileClassifyMotor(-1.0f, &speed));
    EXPECT_EQ(MIXER_MOTOR_STOPPED, mixerProfileClassifyMotor(-0.5f, &speed));
    EXPECT_EQ(MIXER_MOTOR_STOPPED, mixerProfileClassifyMotor(-1.04f, &speed));
    EXPECT_EQ(MIXER_MOTOR_STOPPED, mixerProfileClassifyMotor(-2.5f, &speed));

    EXPECT_EQ(MIXER_MOTOR_TRANSITION, mixerProfileClassifyMotor(-1.2f, &speed));
    EXPECT_NEAR(0.2f, speed, 1e-5f);
    EXPECT_EQ(MIXER_MOTOR_TRANSITION, mixerProfileClassifyMotor(-1.05f, &speed));
    EXPECT_NEAR(0.05f, speed, 1e-5f);
    EXPECT_EQ(MIXER_MOTOR_TRANSITION, mixerProfileClassifyMotor(-2.0f, &speed));
    EXPECT_NEAR(1.0f, speed, 1e-5f);
}

TEST(MixerProfileTest, NotConfiguredWithoutProfile2Motors)
{
    resetAll();
    mixerConfigMutable()->mixerMode = MIXER_CUSTOM_AIRPLANE;
    *customMotorMixerMutable(0) = { 1.0f, 0.0f, 0.0f, 0.0f };

    mixerProfileInit();
    EXPECT_FALSE(mixerProfileIsConfigured());
    EXPECT_FALSE(mixerProfileIsEnabled());

    testBoxProfile2 = true;
    mixerProfileUpdate();
    EXPECT_EQ(0, mixerProfileActive());
    EXPECT_EQ(0, mixerApplyCount);
}

TEST(MixerProfileTest, NotConfiguredForUnsupportedMixer)
{
    resetAll();
    configureVtol();

    // the tricopter mixer and the built-in mixers have no rules for each profile
    mixerConfigMutable()->mixerMode = MIXER_CUSTOM_TRI;
    EXPECT_FALSE(mixerProfileIsConfigured());
    mixerConfigMutable()->mixerMode = MIXER_QUADX;
    EXPECT_FALSE(mixerProfileIsConfigured());

    // 3D is not supported
    mixerConfigMutable()->mixerMode = MIXER_CUSTOM;
    EXPECT_TRUE(mixerProfileIsConfigured());
    testFeatures = FEATURE_3D;
    EXPECT_FALSE(mixerProfileIsConfigured());
}

TEST(MixerProfileTest, InitCountsOutputs)
{
    resetAll();
    configureVtol();

    mixerProfileInit();
    EXPECT_TRUE(mixerProfileIsEnabled());
    EXPECT_EQ(0, mixerProfileActive());

    // the larger of the two motor rule sets
    EXPECT_EQ(3, mixerProfileMotorCount());
    // the highest servo number used in a rule of the two profiles, plus one
    EXPECT_EQ(7, mixerProfileServoOutputCount());
    EXPECT_TRUE(mixerProfileHasServoRules());
    EXPECT_TRUE(mixerProfileHasAirplane());

    EXPECT_EQ(MIXER_CUSTOM_AIRPLANE, mixerProfileMixerMode(0));
    EXPECT_EQ(MIXER_CUSTOM, mixerProfileMixerMode(1));
    mixerProfileConfigMutable()->profile2Platform = MIXER_PLATFORM_AIRPLANE;
    EXPECT_EQ(MIXER_CUSTOM_AIRPLANE, mixerProfileMixerMode(1));
}

TEST(MixerProfileTest, ServoTiltReservesGimbalOutputs)
{
    resetAll();
    configureVtol();
    memset(customServoMixersMutable(0), 0, sizeof(servoMixer_t) * MAX_SERVO_RULES);
    memset(customServoMixers2Mutable(0), 0, sizeof(servoMixer_t) * MAX_SERVO_RULES);
    testFeatures = FEATURE_SERVO_TILT;

    mixerProfileInit();
    EXPECT_EQ(2, mixerProfileServoOutputCount());
    EXPECT_FALSE(mixerProfileHasServoRules());
}

TEST(MixerProfileTest, SwitchFollowsBox)
{
    resetAll();
    configureVtol();
    mixerProfileInit();

    mixerProfileUpdate();
    EXPECT_EQ(0, mixerProfileActive());
    EXPECT_EQ(0, mixerApplyCount);

    testBoxProfile2 = true;
    mixerProfileUpdate();
    EXPECT_EQ(1, mixerProfileActive());
    EXPECT_EQ(1, mixerApplyCount);
    EXPECT_EQ(1, servosApplyCount);
    EXPECT_EQ(1, pidResetCount);
    EXPECT_EQ(2, beepCount);
    EXPECT_EQ(-1, changePidProfileIndex);

    // no new switch while the box does not change
    mixerProfileUpdate();
    EXPECT_EQ(1, mixerApplyCount);

    testBoxProfile2 = false;
    mixerProfileUpdate();
    EXPECT_EQ(0, mixerProfileActive());
    EXPECT_EQ(2, mixerApplyCount);
    EXPECT_EQ(1, beepCount);
}

TEST(MixerProfileTest, PidProfileLinking)
{
    resetAll();
    configureVtol();
    mixerProfileConfigMutable()->pidProfileLinking = true;
    mixerProfileInit();

    testBoxProfile2 = true;
    mixerProfileUpdate();
    EXPECT_EQ(1, changePidProfileIndex);

    testBoxProfile2 = false;
    mixerProfileUpdate();
    EXPECT_EQ(0, changePidProfileIndex);
}

TEST(MixerProfileTest, NoSwitchDuringNavigationOrFailsafe)
{
    const flightModeFlags_e blockingModes[] = { GPS_RESCUE_MODE, AUTOPILOT_MODE, ALT_HOLD_MODE, POS_HOLD_MODE, LAUNCH_MODE };

    for (const flightModeFlags_e mode : blockingModes) {
        resetAll();
        configureVtol();
        mixerProfileInit();

        flightModeFlags = mode;
        testBoxProfile2 = true;
        testBoxTransition = true;
        mixerProfileUpdate();
        EXPECT_EQ(0, mixerProfileActive());
        EXPECT_FALSE(mixerProfileIsTransitionActive());

        // the switch occurs when the mode ends
        flightModeFlags = 0;
        mixerProfileUpdate();
        EXPECT_EQ(1, mixerProfileActive());
        EXPECT_TRUE(mixerProfileIsTransitionActive());
    }

    resetAll();
    configureVtol();
    mixerProfileInit();
    testFailsafeActive = true;
    testBoxProfile2 = true;
    mixerProfileUpdate();
    EXPECT_EQ(0, mixerProfileActive());
}

TEST(MixerProfileTest, TransitionFollowsBox)
{
    resetAll();
    configureVtol();
    mixerProfileInit();

    EXPECT_FALSE(mixerProfileIsTransitionActive());
    testBoxTransition = true;
    mixerProfileUpdate();
    EXPECT_TRUE(mixerProfileIsTransitionActive());
    // transition alone does not change the profile
    EXPECT_EQ(0, mixerProfileActive());

    testBoxTransition = false;
    mixerProfileUpdate();
    EXPECT_FALSE(mixerProfileIsTransitionActive());
}

TEST(MixerProfileTest, MotorStopForEachProfile)
{
    resetAll();
    configureVtol();
    mixerProfileConfigMutable()->motorStop[0] = MIXER_PROFILE_MOTOR_STOP_ON;
    mixerProfileConfigMutable()->motorStop[1] = MIXER_PROFILE_MOTOR_STOP_FEATURE;
    mixerProfileInit();

    EXPECT_TRUE(mixerProfileIsMotorStopEnabled());

    testBoxProfile2 = true;
    mixerProfileUpdate();
    EXPECT_FALSE(mixerProfileIsMotorStopEnabled());
    testFeatures = FEATURE_MOTOR_STOP;
    EXPECT_TRUE(mixerProfileIsMotorStopEnabled());

    mixerProfileConfigMutable()->motorStop[1] = MIXER_PROFILE_MOTOR_STOP_OFF;
    EXPECT_FALSE(mixerProfileIsMotorStopEnabled());
}
