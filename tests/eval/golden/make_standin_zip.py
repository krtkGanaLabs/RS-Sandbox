#!/usr/bin/env python3
"""Makes a tiny stand-in for a Ruckig release zip, to try golden_build.py before the real zip is there.

    python3 make_standin_zip.py <out.zip>      (the folder inside is ruckig-0.0.0/)

The names follow Ruckig (Brake::get_position_brake_trajectory, integrate, Profile::t_precision, InputParameter::validate, ...) but the
bodies are made up. It is not Ruckig and must never be used as a golden repository for a measurement."""
import sys
import zipfile

FILES = {
"LICENSE": "MIT License\n\nCopyright (c) stand-in\n\nPermission is hereby granted, free of charge, to any person obtaining a copy of this software.\n",
"README.md": "# Ruckig stand-in\n\nJerk-limited online trajectory generation (stand-in for tests of the golden builder).\n\n## Usage\n\nCall `update` in the control loop.\n\n## Install\n\nUse CMake.\n",
"CMakeLists.txt": "cmake_minimum_required(VERSION 3.10)\nproject(ruckig VERSION 0.0.0 LANGUAGES CXX)\nadd_library(ruckig src/ruckig/brake.cpp src/ruckig/position-step1.cpp)\ntarget_include_directories(ruckig PUBLIC include)\n",
"include/ruckig/result.hpp": """#pragma once

namespace ruckig {

enum Result {
    Working = 0,
    Finished = 1,
    Error = -1,
    ErrorInvalidInput = -100,
    ErrorTrajectoryDuration = -101,
    ErrorPositionalLimits = -102,
    ErrorExecutionTimeCalculation = -110,
    ErrorSynchronizationCalculation = -111,
};

}  // namespace ruckig
""",
"include/ruckig/utils.hpp": """#pragma once

#include <array>
#include <string>

namespace ruckig {

template<class T>
std::string join(const T& values, size_t size)
{
    std::string result;
    for (size_t i = 0; i < size; ++i) {
        result += (i ? ", " : "") + std::to_string(values[i]);
    }
    return result;
}

inline void integrate(double t, double& p, double& v, double& a, double j)
{
    p = p + t * (v + t * (a / 2 + t * j / 6));
    v = v + t * (a + t * j / 2);
    a = a + t * j;
}

}  // namespace ruckig
""",
"include/ruckig/brake.hpp": """#pragma once

#include <array>

namespace ruckig {

class Brake {
    static constexpr double eps {2.2e-14};

    static void acceleration_brake(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax, std::array<double, 2>& t_brake, std::array<double, 2>& j_brake);
    static void velocity_brake(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax, std::array<double, 2>& t_brake, std::array<double, 2>& j_brake);

public:
    static void get_position_brake_trajectory(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax, std::array<double, 2>& t_brake, std::array<double, 2>& j_brake);
    static void get_velocity_brake_trajectory(double a0, double aMax, double aMin, double jMax, std::array<double, 2>& t_brake, std::array<double, 2>& j_brake);
};

}  // namespace ruckig
""",
"include/ruckig/profile.hpp": """#pragma once

#include <array>
#include <cmath>

#include <ruckig/utils.hpp>

namespace ruckig {

class Profile {
public:
    static constexpr double v_eps {1e-12}, a_eps {1e-12}, j_eps {1e-12}, p_precision {1e-8}, v_precision {1e-8}, a_precision {1e-10}, t_precision {1e-12}, t_max {1e12};

    std::array<double, 7> t, t_sum;
    std::array<double, 7> j, a, v, p;

    bool check(double jf, double vMax, double vMin, double aMax, double aMin) const
    {
        double pp = p[0], vv = v[0], aa = a[0];
        for (size_t i = 0; i < 7; ++i) {
            if (t[i] < 0.0) {
                return false;
            }
            integrate(t[i], pp, vv, aa, j[i]);
        }
        if (std::abs(t_sum[6]) < t_precision) {
            return false;
        }
        return (vv <= vMax + v_precision && vv >= vMin - v_precision && std::abs(jf) >= 0.0 && aMax >= aMin);
    }
};

}  // namespace ruckig
""",
"include/ruckig/trajectory.hpp": """#pragma once

#include <array>

#include <ruckig/profile.hpp>
#include <ruckig/utils.hpp>

namespace ruckig {

template<size_t DOFs>
class Trajectory {
public:
    std::array<Profile, DOFs> profiles;
    double duration {0.0};

    double get_duration() const { return duration; }

    void at_time(double time, std::array<double, DOFs>& new_position, std::array<double, DOFs>& new_velocity, std::array<double, DOFs>& new_acceleration) const
    {
        for (size_t dof = 0; dof < DOFs; ++dof) {
            double p = profiles[dof].p[0], v = profiles[dof].v[0], a = profiles[dof].a[0];
            integrate(time, p, v, a, profiles[dof].j[0]);
            new_position[dof] = p;
            new_velocity[dof] = v;
            new_acceleration[dof] = a;
        }
    }
};

}  // namespace ruckig
""",
"include/ruckig/input_parameter.hpp": """#pragma once

#include <array>
#include <vector>

namespace ruckig {

template<size_t DOFs>
class InputParameter {
public:
    size_t degrees_of_freedom {DOFs};

    std::array<double, DOFs> current_position, current_velocity, current_acceleration;
    std::array<double, DOFs> target_position, target_velocity, target_acceleration;
    std::array<double, DOFs> max_velocity, max_acceleration, max_jerk;

    bool validate(bool check_current_state_within_limits = false, bool check_target_state_within_limits = true) const
    {
        for (size_t dof = 0; dof < degrees_of_freedom; ++dof) {
            if (max_velocity[dof] < 0.0) {
                return false;
            }
            if (max_acceleration[dof] < 0.0) {
                return false;
            }
            if (max_jerk[dof] < 0.0) {
                return false;
            }
            if (check_current_state_within_limits && current_velocity[dof] > max_velocity[dof]) {
                return false;
            }
            if (check_target_state_within_limits && target_velocity[dof] > max_velocity[dof]) {
                return false;
            }
        }
        return true;
    }
};

}  // namespace ruckig
""",
"include/ruckig/output_parameter.hpp": """#pragma once

#include <array>

#include <ruckig/trajectory.hpp>

namespace ruckig {

template<size_t DOFs>
class OutputParameter {
public:
    Trajectory<DOFs> trajectory;
    std::array<double, DOFs> new_position, new_velocity, new_acceleration;
    double time {0.0};
};

}  // namespace ruckig
""",
"include/ruckig/calculator_target.hpp": """#pragma once

#include <ruckig/brake.hpp>
#include <ruckig/input_parameter.hpp>
#include <ruckig/result.hpp>
#include <ruckig/trajectory.hpp>

namespace ruckig {

template<size_t DOFs>
class TargetCalculator {
public:
    Result calculate(const InputParameter<DOFs>& input, Trajectory<DOFs>& trajectory, double delta_time)
    {
        for (size_t dof = 0; dof < DOFs; ++dof) {
            std::array<double, 2> t_brake {}, j_brake {};
            Brake::get_position_brake_trajectory(input.current_velocity[dof], input.current_acceleration[dof], input.max_velocity[dof], -input.max_velocity[dof], input.max_acceleration[dof], -input.max_acceleration[dof], input.max_jerk[dof], t_brake, j_brake);
            Brake::get_velocity_brake_trajectory(input.current_acceleration[dof], input.max_acceleration[dof], -input.max_acceleration[dof], input.max_jerk[dof], t_brake, j_brake);
            trajectory.duration += t_brake[0] + t_brake[1] + delta_time;
        }
        return Result::Working;
    }
};

}  // namespace ruckig
""",
"include/ruckig/ruckig.hpp": """#pragma once

#include <ruckig/calculator_target.hpp>
#include <ruckig/input_parameter.hpp>
#include <ruckig/output_parameter.hpp>
#include <ruckig/result.hpp>

namespace ruckig {

template<size_t DOFs>
class Ruckig {
    TargetCalculator<DOFs> calculator;
    double time {0.0};

public:
    double delta_time;

    explicit Ruckig(double delta_time): delta_time(delta_time) {}

    Result validate_input(const InputParameter<DOFs>& input) const
    {
        return input.validate() ? Result::Working : Result::ErrorInvalidInput;
    }

    Result calculate(const InputParameter<DOFs>& input, Trajectory<DOFs>& trajectory)
    {
        if (!input.validate()) {
            return Result::ErrorInvalidInput;
        }
        return calculator.calculate(input, trajectory, delta_time);
    }

    Result update(const InputParameter<DOFs>& input, OutputParameter<DOFs>& output)
    {
        const Result result = calculate(input, output.trajectory);
        output.time += delta_time;
        output.trajectory.at_time(output.time, output.new_position, output.new_velocity, output.new_acceleration);
        return result;
    }
};

}  // namespace ruckig
""",
"src/ruckig/brake.cpp": """#include <ruckig/brake.hpp>
#include <ruckig/utils.hpp>

namespace ruckig {

void Brake::acceleration_brake(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax, std::array<double, 2>& t_brake, std::array<double, 2>& j_brake)
{
    j_brake[0] = -jMax;
    const double t_to_a_max = (a0 - aMax) / jMax;
    t_brake[0] = t_to_a_max > eps ? t_to_a_max : 0.0;
    double p = 0.0, v = v0, a = a0;
    integrate(t_brake[0], p, v, a, j_brake[0]);
    t_brake[1] = (v > vMax) ? (v - vMax) / aMax : 0.0;
    j_brake[1] = 0.0;
}

void Brake::velocity_brake(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax, std::array<double, 2>& t_brake, std::array<double, 2>& j_brake)
{
    j_brake[0] = -jMax;
    t_brake[0] = (v0 > vMax) ? (a0 - aMin) / jMax : 0.0;
    t_brake[1] = 0.0;
    j_brake[1] = 0.0;
}

void Brake::get_position_brake_trajectory(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax, std::array<double, 2>& t_brake, std::array<double, 2>& j_brake)
{
    t_brake[0] = 0.0;
    t_brake[1] = 0.0;
    j_brake[0] = 0.0;
    j_brake[1] = 0.0;
    if (a0 > aMax) {
        acceleration_brake(v0, a0, vMax, vMin, aMax, aMin, jMax, t_brake, j_brake);
    } else if (v0 > vMax) {
        velocity_brake(v0, a0, vMax, vMin, aMax, aMin, jMax, t_brake, j_brake);
    }
}

void Brake::get_velocity_brake_trajectory(double a0, double aMax, double aMin, double jMax, std::array<double, 2>& t_brake, std::array<double, 2>& j_brake)
{
    t_brake[0] = 0.0;
    t_brake[1] = 0.0;
    j_brake[0] = 0.0;
    j_brake[1] = 0.0;
    if (a0 > aMax) {
        j_brake[0] = -jMax;
        t_brake[0] = (a0 - aMax) / jMax + eps;
    }
}

}  // namespace ruckig
""",
"src/ruckig/position-step1.cpp": """#include <cmath>

#include <ruckig/profile.hpp>
#include <ruckig/utils.hpp>

namespace ruckig {

bool position_step1_valid(Profile& profile, double jf)
{
    double p = 0.0, v = 0.0, a = 0.0;
    for (size_t i = 0; i < 7; ++i) {
        if (profile.t[i] < Profile::t_precision) {
            continue;
        }
        integrate(profile.t[i], p, v, a, profile.j[i]);
    }
    return profile.check(jf, 1.0, -1.0, 1.0, -1.0);
}

}  // namespace ruckig
""",
"test/test-brake.cpp": """#include <doctest/doctest.h>

#include <ruckig/ruckig.hpp>

using namespace ruckig;

TEST_CASE("brake: no brake inside the limits")
{
    std::array<double, 2> t_brake {}, j_brake {};
    Brake::get_position_brake_trajectory(0.0, 0.0, 1.0, -1.0, 1.0, -1.0, 1.0, t_brake, j_brake);
    CHECK(t_brake[0] == 0.0);
    CHECK(std::abs(t_brake[1]) < 1e-8);
}

TEST_CASE("brake: velocity brake is empty without excess acceleration")
{
    std::array<double, 2> t_brake {}, j_brake {};
    Brake::get_velocity_brake_trajectory(0.0, 1.0, -1.0, 1.0, t_brake, j_brake);
    CHECK(t_brake[0] == 0.0);
}
""",
"test/test-input.cpp": """#include <doctest/doctest.h>

#include <ruckig/ruckig.hpp>

using namespace ruckig;

TEST_CASE("input: a negative limit is invalid")
{
    InputParameter<1> input;
    input.max_velocity = {1.0};
    input.max_acceleration = {1.0};
    input.max_jerk = {-1.0};
    input.current_velocity = {0.0};
    input.target_velocity = {0.0};
    CHECK(!input.validate());
}
""",
}


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 1
    with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(FILES):
            info = zipfile.ZipInfo("ruckig-0.0.0/" + path, (2026, 1, 1, 0, 0, 0))
            info.external_attr = 0o644 << 16
            archive.writestr(info, FILES[path])
    print("wrote " + sys.argv[1])
    return 0


if __name__ == "__main__":
    sys.exit(main())
