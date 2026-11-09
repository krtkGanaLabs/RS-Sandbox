#pragma once

// RS Guard: the verb table, compiled in. Generated from verbs/*.json by `rsguard gen`, so APACE reads
// no rule file at run time and nothing next to the exe can loosen the rules.

#include <cstdint>
#include <span>
#include <string_view>

namespace redsquirrel::guard
{
    enum class VerbClass : std::uint8_t
    {
        Read,        // allow, any caller
        View,        // allow, named callers
        SimElseAsk,  // simulation: allow; otherwise ask at the machine
        ProcessEdit, // execution running: refuse; simulation: allow; otherwise ask
        Ask,         // always ask at the machine
        Motion,      // simulation or armed at the machine: allow; otherwise refuse
        Stop,        // always allow, any caller
        Refuse,      // never
    };

    enum class VerbSet : std::uint8_t
    {
        Base,   // the hook's core verbs
        Domain, // APACEApp's registered verbs
        Axis,   // axes.cmd command words
        Local,  // site additions (only ever tighter)
    };

    // "firstArg" is matched against the first argument: "*" means any argument.
    struct ArgRule
    {
        const char* firstArg  = nullptr;
        VerbClass   verbClass = VerbClass::Refuse;
    };

    struct VerbEntry
    {
        const char* name;
        VerbSet     set;
        VerbClass   verbClass;
        bool        checksPaths;     // file paths in the arguments must be inside the allowed folders
        bool        isAxisCommand;   // axes.cmd <axis> <command>: class by command word
        bool        namesAxis;       // first argument is an axis (its own simulation state counts)
        bool        isProposed;      // not in their hook yet
        bool        tightenedLocally;
        ArgRule     argRules[2];
    };

    struct AxisCommandEntry
    {
        const char* name;
        VerbClass   verbClass;
        bool        tightenedLocally;
    };

    std::span<const VerbEntry>        Verbs();
    std::span<const AxisCommandEntry> AxisCommands();
    std::string_view                  TableSource(); // hash of the verb files it was generated from

    const VerbEntry*        FindVerb(std::string_view name);
    const AxisCommandEntry* FindAxisCommand(std::string_view name); // case-insensitive

    std::string_view ClassName(VerbClass verbClass);
    std::string_view SetName(VerbSet set);
}
