#include "RSGuardVerbTable.h"

#include <cctype>

namespace redsquirrel::guard
{
    namespace
    {
#include "RSGuardVerbTable.inl"

        bool EqualsIgnoringCase(std::string_view first, std::string_view second)
        {
            if (first.size() != second.size())
            {
                return false;
            }
            for (std::size_t index = 0; index < first.size(); ++index)
            {
                if (std::tolower(static_cast<unsigned char>(first[index])) !=
                    std::tolower(static_cast<unsigned char>(second[index])))
                {
                    return false;
                }
            }
            return true;
        }
    }

    std::span<const VerbEntry> Verbs()
    {
        return GeneratedVerbs;
    }

    std::span<const AxisCommandEntry> AxisCommands()
    {
        return GeneratedAxisCommands;
    }

    std::string_view TableSource()
    {
        return GeneratedFrom;
    }

    const VerbEntry* FindVerb(std::string_view name)
    {
        for (const VerbEntry& entry : GeneratedVerbs)
        {
            if (name == entry.name)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    const AxisCommandEntry* FindAxisCommand(std::string_view name)
    {
        for (const AxisCommandEntry& entry : GeneratedAxisCommands)
        {
            if (EqualsIgnoringCase(name, entry.name))
            {
                return &entry;
            }
        }
        return nullptr;
    }

    std::string_view ClassName(VerbClass verbClass)
    {
        switch (verbClass)
        {
        case VerbClass::Read: return "read";
        case VerbClass::View: return "view";
        case VerbClass::SimElseAsk: return "sim_else_ask";
        case VerbClass::ProcessEdit: return "process_edit";
        case VerbClass::Ask: return "ask";
        case VerbClass::Motion: return "motion";
        case VerbClass::Stop: return "stop";
        case VerbClass::Refuse: return "refuse";
        }
        return "refuse";
    }

    std::string_view SetName(VerbSet set)
    {
        switch (set)
        {
        case VerbSet::Base: return "base";
        case VerbSet::Domain: return "domain";
        case VerbSet::Axis: return "axis";
        case VerbSet::Local: return "local";
        }
        return "local";
    }
}
