#!/usr/bin/env python3
"""Writes the invented machine code base of the demo world into world_src/ (run once, the output is committed)."""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "world_src")
NS = "mach"

# class: (module, name, includes, members, methods); method: (return, signature, doc, body lines, const)
def M(ret, sig, doc, body, const=False):
    return (ret, sig, doc, body, const)

C = []
def cls(module, name, includes, members, methods, brief):
    C.append((module, name, includes, members, methods, brief))

# ---- common ----
cls("common", "Logger", ["<string>", "<vector>", "<mutex>"],
    [("mutable std::mutex", "mGuard", ""), ("std::vector<std::string>", "mLines", ""), ("int", "mLevel", " = 1")],
    [M("void", "SetLevel(int level)", "Messages below the level are dropped.", ["mLevel = level;"]),
     M("void", "Write(int level, const std::string& text)", "Stores one line of the log.",
       ["if (level < mLevel)", "\treturn;", "const std::lock_guard<std::mutex> lock(mGuard);", "mLines.push_back(text);"]),
     M("void", "Info(const std::string& text)", "Shortcut for a normal message.", ["Write(1, text);"]),
     M("void", "Error(const std::string& text)", "Shortcut for an error message.", ["Write(3, \"error: \" + text);"]),
     M("std::size_t", "Count()", "Number of stored lines.", ["const std::lock_guard<std::mutex> lock(mGuard);", "return mLines.size();"], True),
     M("void", "Clear()", "Drops all stored lines.", ["const std::lock_guard<std::mutex> lock(mGuard);", "mLines.clear();"])],
    "Collects the log lines of the machine software.")
cls("common", "Config", ["<map>", "<string>", "<optional>"],
    [("std::map<std::string, std::string>", "mValues", "")],
    [M("void", "Set(const std::string& key, const std::string& value)", "Stores a value.", ["mValues[key] = value;"]),
     M("std::optional<std::string>", "Get(const std::string& key)", "Returns the value of a key, if there is one.",
       ["const auto found = mValues.find(key);", "if (found == mValues.end())", "\treturn std::nullopt;", "return found->second;"], True),
     M("double", "GetNumber(const std::string& key, double fallback)", "A numeric value, or the fallback.",
       ["const auto text = Get(key);", "if (!text)", "\treturn fallback;", "return std::stod(*text);"], True),
     M("bool", "Has(const std::string& key)", "True when the key is stored.", ["return (mValues.count(key) > 0);"], True),
     M("bool", "Parse(const std::string& line)", "Reads one 'key = value' line.",
       ["const std::size_t split = line.find('=');", "if (split == std::string::npos)", "\treturn false;",
        "Set(line.substr(0, split), line.substr(split + 1));", "return true;"]),
     M("std::size_t", "Size()", "Number of stored keys.", ["return mValues.size();"], True)],
    "Key and value settings of the machine.")
cls("common", "WorkQueue", ["<deque>", "<functional>", "<mutex>"],
    [("mutable std::mutex", "mGuard", ""), ("std::deque<std::function<void()>>", "mJobs", "")],
    [M("void", "Push(std::function<void()> job)", "Adds a job at the end.",
       ["const std::lock_guard<std::mutex> lock(mGuard);", "mJobs.push_back(std::move(job));"]),
     M("bool", "RunOne()", "Runs the oldest job; false when the queue is empty.",
       ["std::function<void()> job;", "{", "\tconst std::lock_guard<std::mutex> lock(mGuard);", "\tif (mJobs.empty())", "\t\treturn false;",
        "\tjob = std::move(mJobs.front());", "\tmJobs.pop_front();", "}", "job();", "return true;"]),
     M("std::size_t", "Pending()", "Number of waiting jobs.", ["const std::lock_guard<std::mutex> lock(mGuard);", "return mJobs.size();"], True),
     M("void", "Drain()", "Runs all jobs.", ["while (RunOne())", "{", "}"]),
     M("void", "Clear()", "Drops the waiting jobs.", ["const std::lock_guard<std::mutex> lock(mGuard);", "mJobs.clear();"])],
    "A mutex-protected list of jobs for the cycle thread.")
cls("common", "Timer", ["<chrono>"],
    [("std::chrono::steady_clock::time_point", "mStart", " = std::chrono::steady_clock::now()")],
    [M("void", "Restart()", "Starts counting from now.", ["mStart = std::chrono::steady_clock::now();"]),
     M("double", "ElapsedSeconds()", "Seconds since the start.",
       ["const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - mStart;", "return elapsed.count();"], True),
     M("bool", "Expired(double seconds)", "True when the time is over.", ["return (ElapsedSeconds() >= seconds);"], True),
     M("double", "ElapsedMilliseconds()", "Milliseconds since the start.", ["return (ElapsedSeconds() * 1000.0);"], True),
     M("double", "Remaining(double seconds)", "Seconds left until the time is over, never negative.",
       ["const double left = seconds - ElapsedSeconds();", "return (left > 0.0 ? left : 0.0);"], True)],
    "A stopwatch for timeouts and step durations.")
cls("common", "Units", ["<cmath>"],
    [("double", "mPulsesPerMillimetre", " = 1000.0")],
    [M("void", "SetResolution(double pulsesPerMillimetre)", "Pulses per millimetre of one axis.", ["mPulsesPerMillimetre = pulsesPerMillimetre;"]),
     M("long", "ToPulses(double millimetres)", "Millimetres to encoder pulses.", ["return std::lround(millimetres * mPulsesPerMillimetre);"], True),
     M("double", "ToMillimetres(long pulses)", "Encoder pulses to millimetres.", ["return (static_cast<double>(pulses) / mPulsesPerMillimetre);"], True),
     M("double", "DegreesToRadians(double degrees)", "Angle conversion.", ["return (degrees * 3.14159265358979 / 180.0);"], True),
     M("double", "Resolution()", "Pulses per millimetre.", ["return mPulsesPerMillimetre;"], True)],
    "Conversions between machine and drive units.")

# ---- motion ----
cls("motion", "Limits", ["<algorithm>"],
    [("double", "mMinimum", " = -100.0"), ("double", "mMaximum", " = 100.0"), ("double", "mMaxSpeed", " = 50.0")],
    [M("void", "SetRange(double minimum, double maximum)", "The travel range of an axis.", ["mMinimum = minimum;", "mMaximum = maximum;"]),
     M("bool", "Contains(double position)", "True when the position is inside the range.", ["return (position >= mMinimum && position <= mMaximum);"], True),
     M("double", "Clamp(double position)", "Moves a position into the range.", ["return std::clamp(position, mMinimum, mMaximum);"], True),
     M("void", "SetMaxSpeed(double speed)", "Speed limit in millimetres per second.", ["mMaxSpeed = speed;"]),
     M("double", "MaxSpeed()", "The speed limit.", ["return mMaxSpeed;"], True),
     M("double", "Span()", "Length of the travel range.", ["return (mMaximum - mMinimum);"], True)],
    "Travel range and speed limit of an axis.")
cls("motion", "Profile", ["<cmath>", '"Limits.h"'],
    [("double", "mAcceleration", " = 500.0"), ("double", "mCruiseSpeed", " = 40.0"), ("Limits", "mLimits", "")],
    [M("void", "SetLimits(const Limits& limits)", "The limits the profile has to respect.", ["mLimits = limits;"]),
     M("void", "SetAcceleration(double acceleration)", "Acceleration in millimetres per second squared.", ["mAcceleration = acceleration;"]),
     M("double", "CruiseSpeed()", "Cruise speed, reduced to the limit.",
       ["return (mCruiseSpeed < mLimits.MaxSpeed() ? mCruiseSpeed : mLimits.MaxSpeed());"], True),
     M("double", "RampTime()", "Seconds to reach the cruise speed.", ["return (CruiseSpeed() / mAcceleration);"], True),
     M("double", "Duration(double distance)", "Seconds a move of the distance takes.",
       ["const double ramp = RampTime();", "const double rampDistance = 0.5 * mAcceleration * ramp * ramp;",
        "const double length = std::fabs(distance);", "if (length <= 2.0 * rampDistance)", "\treturn (2.0 * std::sqrt(length / mAcceleration));",
        "return (2.0 * ramp + (length - 2.0 * rampDistance) / CruiseSpeed());"], True)],
    "Trapezoid speed profile of a move.")
cls("motion", "AxisController", ["<string>", '"Limits.h"', '"Profile.h"', '"../common/Logger.h"'],
    [("std::string", "mName", ""), ("double", "mPosition", " = 0.0"), ("double", "mTarget", " = 0.0"), ("bool", "mHomed", " = false"),
     ("Limits", "mLimits", ""), ("Profile", "mProfile", ""), ("Logger*", "mLog", " = nullptr")],
    [M("void", "Configure(const std::string& name, const Limits& limits, Logger* log)", "Name, limits and log of the axis.",
       ["mName = name;", "mLimits = limits;", "mProfile.SetLimits(limits);", "mLog = log;"]),
     M("bool", "MoveTo(double target)", "Starts an absolute move; false when the target is outside the range.",
       ["if (!mHomed || !mLimits.Contains(target))", "{", "\tif (mLog)", "\t\tmLog->Error(mName + \": move refused\");", "\treturn false;", "}",
        "mTarget = target;", "return true;"]),
     M("void", "Step(double seconds)", "Advances the simulated drive.",
       ["const double distance = mTarget - mPosition;", "const double maxStep = mProfile.CruiseSpeed() * seconds;",
        "if (distance > maxStep)", "\tmPosition += maxStep;", "else if (distance < -maxStep)", "\tmPosition -= maxStep;", "else", "\tmPosition = mTarget;"]),
     M("void", "SetHomed(bool homed)", "Called by the homing when the reference is known.", ["mHomed = homed;", "mPosition = 0.0;", "mTarget = 0.0;"]),
     M("bool", "InPosition()", "True when the target is reached.", ["return (mPosition == mTarget);"], True),
     M("double", "Position()", "Current position in millimetres.", ["return mPosition;"], True),
     M("bool", "IsHomed()", "True after a successful homing.", ["return mHomed;"], True)],
    "One simulated axis with limits and a speed profile.")
cls("motion", "MultiAxis", ["<vector>", '"AxisController.h"'],
    [("std::vector<AxisController*>", "mAxes", "")],
    [M("void", "Add(AxisController* axis)", "Adds an axis to the group.", ["mAxes.push_back(axis);"]),
     M("bool", "MoveAllTo(const std::vector<double>& targets)", "Moves every axis; nothing moves when one target is refused.",
       ["if (targets.size() != mAxes.size())", "\treturn false;", "for (std::size_t index = 0; index < mAxes.size(); ++index)", "{",
        "\tif (!mAxes[index]->MoveTo(targets[index]))", "\t\treturn false;", "}", "return true;"]),
     M("void", "Step(double seconds)", "Steps all axes.", ["for (AxisController* axis : mAxes)", "\taxis->Step(seconds);"]),
     M("bool", "AllInPosition()", "True when every axis is in position.",
       ["for (const AxisController* axis : mAxes)", "{", "\tif (!axis->InPosition())", "\t\treturn false;", "}", "return true;"], True),
     M("std::size_t", "Count()", "Number of axes in the group.", ["return mAxes.size();"], True)],
    "A group of axes that move together.")
cls("motion", "Homing", ["<vector>", '"AxisController.h"', '"../common/Timer.h"'],
    [("AxisController*", "mAxis", " = nullptr"), ("double", "mTimeout", " = 10.0"), ("Timer", "mTimer", "")],
    [M("void", "Attach(AxisController* axis)", "The axis to home.", ["mAxis = axis;"]),
     M("void", "SetTimeout(double seconds)", "Seconds before the homing fails.", ["mTimeout = seconds;"]),
     M("void", "Start()", "Starts the homing run.", ["mTimer.Restart();"]),
     M("bool", "Poll(bool referenceSensor)", "Called every cycle; true when the homing is done.",
       ["if (!mAxis)", "\treturn false;", "if (referenceSensor)", "{", "\tmAxis->SetHomed(true);", "\treturn true;", "}", "return false;"]),
     M("bool", "TimedOut()", "True when the homing took too long.", ["return mTimer.Expired(mTimeout);"], True)],
    "Reference run of one axis.")

# ---- process ----
cls("process", "StepResult", ["<string>"],
    [("bool", "mOk", " = true"), ("std::string", "mMessage", "")],
    [M("void", "Fail(const std::string& message)", "Marks the step as failed.", ["mOk = false;", "mMessage = message;"]),
     M("bool", "Ok()", "True when the step went well.", ["return mOk;"], True),
     M("const std::string&", "Message()", "The failure message.", ["return mMessage;"], True),
     M("void", "Reset()", "Back to the success state.", ["mOk = true;", "mMessage.clear();"]),
     M("std::string", "Describe()", "Text for the log.", ["return (mOk ? std::string(\"ok\") : \"failed: \" + mMessage);"], True)],
    "Outcome of one process step.")
cls("process", "Step", ["<functional>", "<string>", '"StepResult.h"'],
    [("std::string", "mName", ""), ("std::function<StepResult()>", "mAction", "")],
    [M("void", "Define(const std::string& name, std::function<StepResult()> action)", "Name and action of the step.",
       ["mName = name;", "mAction = std::move(action);"]),
     M("StepResult", "Run()", "Runs the action.",
       ["StepResult result;", "if (!mAction)", "{", "\tresult.Fail(\"no action\");", "\treturn result;", "}", "return mAction();"]),
     M("const std::string&", "Name()", "The step name.", ["return mName;"], True),
     M("bool", "IsDefined()", "True when the step has an action.", ["return static_cast<bool>(mAction);"], True)],
    "One step of a process flow.")
cls("process", "Recipe", ["<string>", "<vector>", '"../common/Config.h"'],
    [("std::string", "mName", ""), ("std::vector<std::string>", "mStepNames", ""), ("Config", "mSettings", "")],
    [M("void", "SetName(const std::string& name)", "Name of the recipe.", ["mName = name;"]),
     M("void", "AddStep(const std::string& stepName)", "Appends a step to the recipe.", ["mStepNames.push_back(stepName);"]),
     M("const std::vector<std::string>&", "StepNames()", "The steps in order.", ["return mStepNames;"], True),
     M("Config&", "Settings()", "Recipe values such as the pressure.", ["return mSettings;"]),
     M("bool", "Load(const std::vector<std::string>& lines)", "Reads steps and settings from text lines.",
       ["for (const std::string& line : lines)", "{", "\tif (line.rfind(\"step \", 0) == 0)", "\t\tAddStep(line.substr(5));",
        "\telse if (!mSettings.Parse(line))", "\t\treturn false;", "}", "return !mStepNames.empty();"]),
     M("const std::string&", "Name()", "The recipe name.", ["return mName;"], True)],
    "A named list of steps and its settings.")
cls("process", "ProcessFlow", ["<vector>", '"Step.h"', '"Recipe.h"', '"../common/Logger.h"'],
    [("std::vector<Step>", "mSteps", ""), ("std::size_t", "mCurrent", " = 0"), ("Logger*", "mLog", " = nullptr")],
    [M("void", "SetLog(Logger* log)", "Where the flow writes its messages.", ["mLog = log;"]),
     M("void", "AddStep(Step step)", "Appends a step.", ["mSteps.push_back(std::move(step));"]),
     M("bool", "RunCycle()", "Runs all steps; stops at the first failed step.",
       ["mCurrent = 0;", "while (mCurrent < mSteps.size())", "{", "\tconst StepResult result = mSteps[mCurrent].Run();",
        "\tif (!result.Ok())", "\t{", "\t\tif (mLog)", "\t\t\tmLog->Error(mSteps[mCurrent].Name() + \" \" + result.Describe());", "\t\treturn false;", "\t}",
        "\t++mCurrent;", "}", "return true;"]),
     M("std::size_t", "CurrentIndex()", "Index of the running or failed step.", ["return mCurrent;"], True),
     M("std::size_t", "StepCount()", "Number of steps.", ["return mSteps.size();"], True),
     M("void", "Clear()", "Removes all steps.", ["mSteps.clear();", "mCurrent = 0;"])],
    "Runs the steps of a recipe in order.")
cls("process", "CycleRunner", ["<chrono>", '"ProcessFlow.h"', '"../common/Timer.h"'],
    [("ProcessFlow*", "mFlow", " = nullptr"), ("int", "mCycles", " = 0"), ("int", "mFailures", " = 0"), ("Timer", "mTimer", "")],
    [M("void", "Attach(ProcessFlow* flow)", "The flow to run.", ["mFlow = flow;"]),
     M("bool", "RunOnce()", "Runs one cycle and counts it.",
       ["if (!mFlow)", "\treturn false;", "mTimer.Restart();", "const bool ok = mFlow->RunCycle();", "++mCycles;", "if (!ok)", "\t++mFailures;", "return ok;"]),
     M("int", "Cycles()", "Number of cycles run.", ["return mCycles;"], True),
     M("int", "Failures()", "Number of failed cycles.", ["return mFailures;"], True),
     M("double", "LastDuration()", "Seconds the last cycle took.", ["return mTimer.ElapsedSeconds();"], True),
     M("double", "FailureRate()", "Share of failed cycles.", ["return (mCycles == 0 ? 0.0 : static_cast<double>(mFailures) / mCycles);"], True)],
    "Runs a flow again and again and keeps the counters.")

# ---- io ----
cls("io", "DigitalOutput", ["<string>"],
    [("std::string", "mName", ""), ("bool", "mState", " = false"), ("int", "mSwitchCount", " = 0")],
    [M("void", "SetName(const std::string& name)", "Name of the output.", ["mName = name;"]),
     M("void", "Set(bool state)", "Switches the output.", ["if (state != mState)", "\t++mSwitchCount;", "mState = state;"]),
     M("bool", "Get()", "The current state.", ["return mState;"], True),
     M("int", "SwitchCount()", "How often the output changed.", ["return mSwitchCount;"], True),
     M("const std::string&", "Name()", "The output name.", ["return mName;"], True)],
    "One digital output of the I/O card.")
cls("io", "Sensor", ["<string>", '"../common/Timer.h"'],
    [("std::string", "mName", ""), ("bool", "mRaw", " = false"), ("bool", "mStable", " = false"), ("double", "mDebounce", " = 0.02"), ("Timer", "mChanged", "")],
    [M("void", "SetDebounce(double seconds)", "Changes shorter than this are ignored.", ["mDebounce = seconds;"]),
     M("void", "Feed(bool raw)", "Called every cycle with the raw input.",
       ["if (raw != mRaw)", "{", "\tmRaw = raw;", "\tmChanged.Restart();", "}", "if (mChanged.Expired(mDebounce))", "\tmStable = mRaw;"]),
     M("bool", "Active()", "The debounced state.", ["return mStable;"], True),
     M("bool", "RawActive()", "The raw state.", ["return mRaw;"], True),
     M("double", "Debounce()", "The debounce time.", ["return mDebounce;"], True),
     M("void", "SetName(const std::string& name)", "Name of the sensor.", ["mName = name;"])],
    "A digital input with a debounce time.")
cls("io", "ValveDriver", ["<string>", '"DigitalOutput.h"', '"Sensor.h"'],
    [("DigitalOutput", "mOutput", ""), ("Sensor", "mClosedSensor", ""), ("bool", "mOpen", " = false")],
    [M("void", "Open()", "Switches the valve on.", ["mOutput.Set(true);", "mOpen = true;"]),
     M("void", "Close()", "Switches the valve off.", ["mOutput.Set(false);", "mOpen = false;"]),
     M("bool", "IsOpen()", "The commanded state.", ["return mOpen;"], True),
     M("bool", "IsClosedConfirmed()", "True when the closed sensor answered.", ["return mClosedSensor.Active();"], True),
     M("void", "FeedClosedSensor(bool raw)", "Called every cycle with the sensor input.", ["mClosedSensor.Feed(raw);"]),
     M("int", "SwitchCount()", "How often the valve switched.", ["return mOutput.SwitchCount();"], True)],
    "A pneumatic valve with a closed sensor.")
cls("io", "ValveCommand", ["<string>", '"ValveDriver.h"', '"../common/Timer.h"'],
    [("ValveDriver*", "mValve", " = nullptr"), ("double", "mTimeout", " = 2.0"), ("Timer", "mTimer", "")],
    [M("void", "Attach(ValveDriver* valve)", "The valve to command.", ["mValve = valve;"]),
     M("bool", "Execute(const std::string& command)", "Runs 'open' or 'close'; false for any other command.",
       ["if (!mValve)", "\treturn false;", "if (command == \"open\")", "{", "\tmValve->Open();", "\treturn true;", "}",
        "if (command == \"close\")", "{", "\tmValve->Close();", "\tmTimer.Restart();", "\treturn true;", "}", "return false;"]),
     M("bool", "WaitForClosed()", "True when the closed sensor answered in time.",
       ["if (!mValve)", "\treturn false;", "return (mValve->IsClosedConfirmed() && !mTimer.Expired(mTimeout));"]),
     M("bool", "TimedOut()", "True when the sensor did not answer in time.", ["return (mTimer.Expired(mTimeout) && !mValve->IsClosedConfirmed());"], True),
     M("void", "SetTimeout(double seconds)", "Time the closed sensor may take.", ["mTimeout = seconds;"])],
    "Open and Close commands for a valve.")
cls("io", "Gripper", ["<string>", '"DigitalOutput.h"', '"Sensor.h"'],
    [("DigitalOutput", "mVacuum", ""), ("Sensor", "mPartSensor", ""), ("bool", "mHolding", " = false")],
    [M("void", "Grip()", "Switches the vacuum on.", ["mVacuum.Set(true);", "mHolding = true;"]),
     M("void", "Release()", "Switches the vacuum off.", ["mVacuum.Set(false);", "mHolding = false;"]),
     M("bool", "HasPart()", "True when the part sensor sees a part.", ["return mPartSensor.Active();"], True),
     M("bool", "IsHolding()", "The commanded state.", ["return mHolding;"], True),
     M("void", "FeedPartSensor(bool raw)", "Called every cycle.", ["mPartSensor.Feed(raw);"]),
     M("bool", "Lost()", "True when the gripper holds but sees no part.", ["return (mHolding && !HasPart());"], True)],
    "A vacuum gripper with a part sensor.")

# ---- planning ----
cls("planning", "Grid", ["<vector>"],
    [("int", "mWidth", " = 0"), ("int", "mHeight", " = 0"), ("std::vector<bool>", "mBlocked", "")],
    [M("void", "Resize(int width, int height)", "Sets the size; all cells are free.", ["mWidth = width;", "mHeight = height;", "mBlocked.assign(static_cast<std::size_t>(width) * height, false);"]),
     M("bool", "Inside(int column, int row)", "True when the cell exists.", ["return (column >= 0 && row >= 0 && column < mWidth && row < mHeight);"], True),
     M("void", "Block(int column, int row)", "Marks a cell as blocked.", ["if (Inside(column, row))", "\tmBlocked[static_cast<std::size_t>(row) * mWidth + column] = true;"]),
     M("bool", "IsFree(int column, int row)", "True for an existing, free cell.",
       ["return (Inside(column, row) && !mBlocked[static_cast<std::size_t>(row) * mWidth + column]);"], True),
     M("int", "Width()", "Columns.", ["return mWidth;"], True),
     M("int", "Height()", "Rows.", ["return mHeight;"], True)],
    "A grid of stations with blocked cells.")
cls("planning", "Route", ["<vector>"],
    [("std::vector<int>", "mCells", "")],
    [M("void", "Append(int cell)", "Adds a cell to the route.", ["mCells.push_back(cell);"]),
     M("std::size_t", "Length()", "Number of cells.", ["return mCells.size();"], True),
     M("bool", "Empty()", "True when there is no route.", ["return mCells.empty();"], True),
     M("int", "At(std::size_t index)", "Cell number at the position.", ["return mCells.at(index);"], True),
     M("void", "Reverse()", "Turns the route around.", ["std::vector<int> turned(mCells.rbegin(), mCells.rend());", "mCells = std::move(turned);"]),
     M("void", "Clear()", "Removes all cells.", ["mCells.clear();"])],
    "A list of grid cells from start to goal.")
cls("planning", "Collision", ["<algorithm>", "<cmath>", "<cstdlib>", '"Grid.h"'],
    [("double", "mClearance", " = 1.0")],
    [M("void", "SetClearance(double clearance)", "Minimum distance to a blocked cell.", ["mClearance = clearance;"]),
     M("bool", "CellFree(const Grid& grid, int column, int row)", "True when the cell is free.", ["return grid.IsFree(column, row);"], True),
     M("bool", "SegmentFree(const Grid& grid, int fromColumn, int fromRow, int toColumn, int toRow)", "Walks a straight line over the grid.",
       ["const int steps = std::max(std::abs(toColumn - fromColumn), std::abs(toRow - fromRow));", "for (int step = 0; step <= steps; ++step)", "{",
        "\tconst double share = (steps == 0 ? 0.0 : static_cast<double>(step) / steps);",
        "\tconst int column = static_cast<int>(std::lround(fromColumn + share * (toColumn - fromColumn)));",
        "\tconst int row = static_cast<int>(std::lround(fromRow + share * (toRow - fromRow)));", "\tif (!CellFree(grid, column, row))", "\t\treturn false;", "}", "return true;"], True),
     M("double", "Clearance()", "The clearance.", ["return mClearance;"], True)],
    "Collision checks of cells and straight segments.")
cls("planning", "PathPlanner", ["<queue>", "<vector>", '"Grid.h"', '"Route.h"', '"Collision.h"'],
    [("const Grid*", "mGrid", " = nullptr"), ("Collision", "mCollision", "")],
    [M("void", "SetGrid(const Grid* grid)", "The grid to plan on.", ["mGrid = grid;"]),
     M("Route", "Plan(int fromCell, int toCell)", "Breadth-first search between two cells; empty when there is none.",
       ["Route route;", "if (!mGrid)", "\treturn route;", "const int width = mGrid->Width();", "std::vector<int> parent(static_cast<std::size_t>(width) * mGrid->Height(), -2);",
        "std::queue<int> open;", "parent[fromCell] = -1;", "open.push(fromCell);", "while (!open.empty())", "{", "\tconst int cell = open.front();", "\topen.pop();",
        "\tif (cell == toCell)", "\t\tbreak;", "\tfor (const int next : Neighbours(cell))", "\t{", "\t\tif (parent[next] != -2)", "\t\t\tcontinue;", "\t\tparent[next] = cell;", "\t\topen.push(next);", "\t}", "}",
        "if (parent[toCell] == -2)", "\treturn route;", "for (int cell = toCell; cell != -1; cell = parent[cell])", "\troute.Append(cell);", "route.Reverse();", "return route;"]),
     M("std::vector<int>", "Neighbours(int cell)", "The free cells next to a cell.",
       ["std::vector<int> found;", "const int width = mGrid->Width();", "const int column = cell % width;", "const int row = cell / width;",
        "if (mCollision.CellFree(*mGrid, column + 1, row))", "\tfound.push_back(cell + 1);", "if (mCollision.CellFree(*mGrid, column - 1, row))", "\tfound.push_back(cell - 1);",
        "if (mCollision.CellFree(*mGrid, column, row + 1))", "\tfound.push_back(cell + width);", "if (mCollision.CellFree(*mGrid, column, row - 1))", "\tfound.push_back(cell - width);", "return found;"]),
     M("int", "Cost(int fromCell, int toCell)", "Number of steps between two cells, or -1.",
       ["const Route route = Plan(fromCell, toCell);", "return (route.Empty() ? -1 : static_cast<int>(route.Length()) - 1);"])],
    "Finds the shortest route between two stations.")

# ---- ui ----
cls("ui", "StatusPanel", ["<string>", "<vector>", '"../common/Logger.h"'],
    [("std::vector<std::string>", "mRows", ""), ("Logger*", "mLog", " = nullptr")],
    [M("void", "SetLog(Logger* log)", "Source of the last messages.", ["mLog = log;"]),
     M("void", "SetRow(std::size_t index, const std::string& text)", "Writes one status row.",
       ["if (index >= mRows.size())", "\tmRows.resize(index + 1);", "mRows[index] = text;"]),
     M("std::string", "Render()", "All rows as one text.", ["std::string text;", "for (const std::string& row : mRows)", "\ttext += row + \"\\n\";", "return text;"], True),
     M("std::size_t", "RowCount()", "Number of rows.", ["return mRows.size();"], True),
     M("void", "Clear()", "Removes the rows.", ["mRows.clear();"])],
    "Shows the machine state as text rows.")
cls("ui", "AxisPanel", ["<string>", '"../motion/AxisController.h"'],
    [("const AxisController*", "mAxis", " = nullptr")],
    [M("void", "Show(const AxisController* axis)", "The axis to display.", ["mAxis = axis;"]),
     M("std::string", "Title()", "Name and homing state.", ["if (!mAxis)", "\treturn \"no axis\";", "return (mAxis->IsHomed() ? \"homed\" : \"not homed\");"], True),
     M("std::string", "PositionText()", "The position with a unit.", ["if (!mAxis)", "\treturn {};", "return std::to_string(mAxis->Position()) + \" mm\";"], True),
     M("bool", "CanMove()", "True when a move may be started.", ["return (mAxis && mAxis->IsHomed());"], True),
     M("bool", "Visible()", "True when an axis is shown.", ["return (mAxis != nullptr);"], True)],
    "Displays one axis.")
cls("ui", "FlowPanel", ["<string>", '"../process/ProcessFlow.h"'],
    [("const ProcessFlow*", "mFlow", " = nullptr")],
    [M("void", "Show(const ProcessFlow* flow)", "The flow to display.", ["mFlow = flow;"]),
     M("std::string", "Progress()", "Text such as '2 of 5'.",
       ["if (!mFlow)", "\treturn {};", "return std::to_string(mFlow->CurrentIndex()) + \" of \" + std::to_string(mFlow->StepCount());"], True),
     M("bool", "Finished()", "True when all steps ran.", ["return (mFlow && mFlow->CurrentIndex() >= mFlow->StepCount());"], True),
     M("bool", "Visible()", "True when a flow is shown.", ["return (mFlow != nullptr);"], True),
     M("int", "Percent()", "Progress in percent.",
       ["if (!mFlow || mFlow->StepCount() == 0)", "\treturn 0;", "return static_cast<int>(100 * mFlow->CurrentIndex() / mFlow->StepCount());"], True)],
    "Displays the progress of a process flow.")

def guard_name(name):
    return name

def method_h(m):
    ret, sig, doc, body, const = m
    return ["\t// " + doc, "\t%s %s%s;" % (ret, sig, " const" if const else "")]

def header(module, name, includes, members, methods, brief):
    std = [i for i in includes if i.startswith("<")]
    local = [i for i in includes if i.startswith('"')]
    lines = ["#pragma once", "//", "// " + brief, "// Module: " + module, "// Part of the invented machine code base of the demo world; it moves nothing real.", "//", ""]
    lines += ["#include " + i for i in std]
    lines += ["#include " + i for i in local]
    lines += ["", "namespace " + NS, "{", "class " + name, "{", "public:"]
    for m in methods:
        lines += method_h(m)
    lines += ["", "private:"]
    for typ, member, init in members:
        lines.append("\t%s %s%s;" % (typ, member, init))
    lines += ["};", "}"]
    return "\n".join(lines) + "\n"

def source(module, name, includes, members, methods, brief):
    lines = ['#include "%s.h"' % name, "", "namespace " + NS, "{"]
    first = True
    for ret, sig, doc, body, const in methods:
        if not first:
            lines.append("")
        first = False
        lines += ["// " + doc, "%s %s::%s%s" % (ret, name, sig, " const" if const else ""), "{"]
        lines += ["\t" + b if b else "" for b in body]
        lines.append("}")
    lines.append("}")
    return "\n".join(lines) + "\n"

def write(path, text):
    full = os.path.join(OUT, path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "w", newline="\n") as f:
        f.write(text)

for entry in C:
    write("%s/%s.h" % (entry[0], entry[1]), header(*entry))
    write("%s/%s.cpp" % (entry[0], entry[1]), source(*entry))

# ---- tests (gtest style, small fixtures) ----
def test_file(name, includes, tests):
    lines = ["// " + name, "#include <gtest/gtest.h>"] + ["#include " + i for i in includes] + ["", "using namespace " + NS + ";", ""]
    for suite, case, body in tests:
        lines += ["TEST(%s, %s)" % (suite, case), "{"] + ["\t" + b if b else "" for b in body] + ["}", ""]
    return "\n".join(lines)

write("tests/motion_test.cpp", test_file("Tests of the motion module", ['"../motion/AxisController.h"', '"../motion/MultiAxis.h"', '"../motion/Homing.h"', '"../motion/Profile.h"'], [
    ("AxisController", "RefusesMoveBeforeHoming", ["AxisController axis;", "axis.Configure(\"x\", Limits(), nullptr);", "EXPECT_FALSE(axis.MoveTo(10.0));"]),
    ("AxisController", "ReachesTarget", ["AxisController axis;", "axis.Configure(\"x\", Limits(), nullptr);", "axis.SetHomed(true);", "ASSERT_TRUE(axis.MoveTo(20.0));",
        "for (int tick = 0; tick < 100; ++tick)", "\taxis.Step(0.1);", "EXPECT_TRUE(axis.InPosition());", "EXPECT_DOUBLE_EQ(axis.Position(), 20.0);"]),
    ("AxisController", "RefusesTargetOutsideTheRange", ["AxisController axis;", "axis.Configure(\"x\", Limits(), nullptr);", "axis.SetHomed(true);", "EXPECT_FALSE(axis.MoveTo(500.0));"]),
    ("MultiAxis", "MovesAllAxes", ["AxisController first;", "AxisController second;", "first.Configure(\"x\", Limits(), nullptr);", "second.Configure(\"y\", Limits(), nullptr);",
        "first.SetHomed(true);", "second.SetHomed(true);", "MultiAxis group;", "group.Add(&first);", "group.Add(&second);", "ASSERT_TRUE(group.MoveAllTo({ 5.0, 6.0 }));",
        "for (int tick = 0; tick < 50; ++tick)", "\tgroup.Step(0.1);", "EXPECT_TRUE(group.AllInPosition());"]),
    ("MultiAxis", "RejectsWrongTargetCount", ["MultiAxis group;", "AxisController axis;", "group.Add(&axis);", "EXPECT_FALSE(group.MoveAllTo({ 1.0, 2.0 }));"]),
    ("Homing", "FinishesOnTheReferenceSensor", ["AxisController axis;", "axis.Configure(\"x\", Limits(), nullptr);", "Homing homing;", "homing.Attach(&axis);", "homing.Start();",
        "EXPECT_FALSE(homing.Poll(false));", "EXPECT_TRUE(homing.Poll(true));", "EXPECT_TRUE(axis.IsHomed());"]),
    ("Profile", "ShortMoveIsFasterThanLongMove", ["Profile profile;", "EXPECT_LT(profile.Duration(1.0), profile.Duration(100.0));"]),
]))
write("tests/process_test.cpp", test_file("Tests of the process module", ['"../process/ProcessFlow.h"', '"../process/Recipe.h"', '"../process/CycleRunner.h"'], [
    ("ProcessFlow", "RunsAllSteps", ["ProcessFlow flow;", "int count = 0;", "for (int index = 0; index < 3; ++index)", "{", "\tStep step;",
        "\tstep.Define(\"count\", [&count] { ++count; return StepResult(); });", "\tflow.AddStep(step);", "}", "EXPECT_TRUE(flow.RunCycle());", "EXPECT_EQ(count, 3);"]),
    ("ProcessFlow", "StopsAtTheFailedStep", ["ProcessFlow flow;", "Step good;", "good.Define(\"good\", [] { return StepResult(); });", "Step bad;",
        "bad.Define(\"bad\", [] { StepResult result; result.Fail(\"jam\"); return result; });", "flow.AddStep(good);", "flow.AddStep(bad);", "flow.AddStep(good);",
        "EXPECT_FALSE(flow.RunCycle());", "EXPECT_EQ(flow.CurrentIndex(), 1u);"]),
    ("ProcessFlow", "EmptyFlowIsDone", ["ProcessFlow flow;", "EXPECT_TRUE(flow.RunCycle());"]),
    ("Recipe", "LoadsStepsAndSettings", ["Recipe recipe;", "ASSERT_TRUE(recipe.Load({ \"step pick\", \"step place\", \"pressure=0.6\" }));", "EXPECT_EQ(recipe.StepNames().size(), 2u);",
        "EXPECT_DOUBLE_EQ(recipe.Settings().GetNumber(\"pressure\", 0.0), 0.6);"]),
    ("CycleRunner", "CountsFailures", ["ProcessFlow flow;", "Step bad;", "bad.Define(\"bad\", [] { StepResult result; result.Fail(\"jam\"); return result; });", "flow.AddStep(bad);",
        "CycleRunner runner;", "runner.Attach(&flow);", "runner.RunOnce();", "runner.RunOnce();", "EXPECT_EQ(runner.Cycles(), 2);", "EXPECT_EQ(runner.Failures(), 2);"]),
]))
write("tests/io_test.cpp", test_file("Tests of the io module", ['"../io/ValveCommand.h"', '"../io/Gripper.h"', '"../io/Sensor.h"'], [
    ("ValveCommand", "OpensTheValve", ["ValveDriver valve;", "ValveCommand command;", "command.Attach(&valve);", "EXPECT_TRUE(command.Execute(\"open\"));", "EXPECT_TRUE(valve.IsOpen());"]),
    ("ValveCommand", "RefusesUnknownCommands", ["ValveDriver valve;", "ValveCommand command;", "command.Attach(&valve);", "EXPECT_FALSE(command.Execute(\"blow\"));"]),
    ("Gripper", "LostPartIsDetected", ["Gripper gripper;", "gripper.Grip();", "EXPECT_TRUE(gripper.Lost());"]),
    ("Sensor", "StartsInactive", ["Sensor sensor;", "EXPECT_FALSE(sensor.Active());"]),
]))
write("tests/planning_test.cpp", test_file("Tests of the planning module", ['"../planning/PathPlanner.h"'], [
    ("PathPlanner", "FindsAStraightRoute", ["Grid grid;", "grid.Resize(5, 1);", "PathPlanner planner;", "planner.SetGrid(&grid);", "const Route route = planner.Plan(0, 4);", "EXPECT_EQ(route.Length(), 5u);"]),
    ("PathPlanner", "GoesAroundABlockedCell", ["Grid grid;", "grid.Resize(3, 3);", "grid.Block(1, 1);", "PathPlanner planner;", "planner.SetGrid(&grid);", "EXPECT_EQ(planner.Cost(0, 8), 4);"]),
    ("PathPlanner", "NoRouteWhenBlocked", ["Grid grid;", "grid.Resize(3, 1);", "grid.Block(1, 0);", "PathPlanner planner;", "planner.SetGrid(&grid);", "EXPECT_TRUE(planner.Plan(0, 2).Empty());"]),
    ("Collision", "SegmentCrossesABlockedCell", ["Grid grid;", "grid.Resize(4, 1);", "grid.Block(2, 0);", "Collision collision;", "EXPECT_FALSE(collision.SegmentFree(grid, 0, 0, 3, 0));"]),
]))
write("tests/common_test.cpp", test_file("Tests of the common module", ['"../common/Config.h"', '"../common/WorkQueue.h"', '"../common/Units.h"'], [
    ("Config", "ParsesALine", ["Config config;", "ASSERT_TRUE(config.Parse(\"speed=12.5\"));", "EXPECT_DOUBLE_EQ(config.GetNumber(\"speed\", 0.0), 12.5);"]),
    ("Config", "FallbackForMissingKeys", ["Config config;", "EXPECT_DOUBLE_EQ(config.GetNumber(\"missing\", 3.0), 3.0);"]),
    ("WorkQueue", "RunsJobsInOrder", ["WorkQueue queue;", "int last = 0;", "queue.Push([&last] { last = 1; });", "queue.Push([&last] { last = 2; });", "queue.Drain();", "EXPECT_EQ(last, 2);"]),
    ("Units", "RoundTrip", ["Units units;", "EXPECT_NEAR(units.ToMillimetres(units.ToPulses(12.5)), 12.5, 0.001);"]),
]))

# CMakeLists: one target per module.
mods = {}
for module, name, *_ in C:
    mods.setdefault(module, []).append(name)
cmake = ["cmake_minimum_required(VERSION 3.20)", "project(MachineDemo CXX)", "set(CMAKE_CXX_STANDARD 17)", ""]
for module in ["common", "motion", "process", "io", "planning", "ui"]:
    cmake.append("add_library(mach_%s %s)" % (module, " ".join("%s/%s.cpp" % (module, n) for n in mods[module])))
deps = {"motion": ["common"], "process": ["common"], "io": ["common"], "planning": [], "ui": ["motion", "process", "common"]}
cmake.append("")
for module, d in deps.items():
    if d:
        cmake.append("target_link_libraries(mach_%s PUBLIC %s)" % (module, " ".join("mach_" + x for x in d)))
cmake += ["", "find_package(GTest REQUIRED)", "add_executable(mach_tests tests/motion_test.cpp tests/process_test.cpp tests/io_test.cpp tests/planning_test.cpp tests/common_test.cpp)",
          "target_link_libraries(mach_tests mach_motion mach_process mach_io mach_planning mach_common GTest::gtest_main)"]
write("CMakeLists.txt", "\n".join(cmake) + "\n")
