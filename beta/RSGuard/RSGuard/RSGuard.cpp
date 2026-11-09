#include "RSGuard.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>

namespace redsquirrel::guard
{
    namespace
    {
        constexpr std::size_t MaxLoggedLine = 200;

        std::vector<std::string_view> SplitWords(std::string_view line)
        {
            std::vector<std::string_view> words;
            std::size_t                   position = 0;
            while (position < line.size())
            {
                while (position < line.size() && std::isspace(static_cast<unsigned char>(line[position])))
                {
                    ++position;
                }
                const std::size_t start = position;
                while (position < line.size() && !std::isspace(static_cast<unsigned char>(line[position])))
                {
                    ++position;
                }
                if (position > start)
                {
                    words.push_back(line.substr(start, position - start));
                }
            }
            return words;
        }

        // "path=C:\x\y.png" -> "C:\x\y.png"; quotes removed.
        std::string_view ValueOf(std::string_view word)
        {
            if (const std::size_t equals = word.find('='); equals != std::string_view::npos)
            {
                word = word.substr(equals + 1);
            }
            while (!word.empty() && (word.front() == '"' || word.front() == '\''))
            {
                word.remove_prefix(1);
            }
            while (!word.empty() && (word.back() == '"' || word.back() == '\''))
            {
                word.remove_suffix(1);
            }
            return word;
        }

        // A value names a file when it has a folder separator, a drive, or a file extension.
        bool LooksLikePath(std::string_view value)
        {
            if (value.find_first_of("/\\") != std::string_view::npos)
            {
                return true;
            }
            if (value.size() >= 2 && value[1] == ':' && std::isalpha(static_cast<unsigned char>(value[0])))
            {
                return true;
            }
            const std::size_t dot = value.rfind('.');
            return dot != std::string_view::npos && dot > 0 && dot + 1 < value.size() &&
                   std::isalpha(static_cast<unsigned char>(value[dot + 1]));
        }

        std::string ComparableText(const std::filesystem::path& path)
        {
            std::string text = path.lexically_normal().generic_string();
#ifdef _WIN32
            std::transform(text.begin(), text.end(), text.begin(),
                           [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
#endif
            while (text.size() > 1 && text.back() == '/')
            {
                text.pop_back();
            }
            return text;
        }

        bool IsInsideAny(const std::filesystem::path& file, const std::vector<std::filesystem::path>& folders)
        {
            const std::string fileText = ComparableText(file);
            for (const auto& folder : folders)
            {
                const std::string folderText = ComparableText(folder);
                if (fileText.size() > folderText.size() && fileText.compare(0, folderText.size(), folderText) == 0 &&
                    fileText[folderText.size()] == '/')
                {
                    return true;
                }
            }
            return false;
        }

        // Empty when every path argument is inside the allowed folders.
        std::string PathProblem(const std::vector<std::string_view>& words, const MachineState& state)
        {
            for (std::size_t index = 1; index < words.size(); ++index)
            {
                const std::string_view value = ValueOf(words[index]);
                if (!LooksLikePath(value))
                {
                    continue;
                }
                std::filesystem::path file{ std::u8string(value.begin(), value.end()) };
                if (file.is_relative())
                {
                    file = state.workingFolder / file;
                }
                if (state.allowedFolders.empty() || !IsInsideAny(file, state.allowedFolders))
                {
                    return "path outside the allowed folders: " + std::string(value);
                }
            }
            return {};
        }

        VerbClass ClassWithArguments(const VerbEntry& entry, const std::vector<std::string_view>& words)
        {
            for (const ArgRule& rule : entry.argRules)
            {
                if (rule.firstArg == nullptr || words.size() < 2)
                {
                    continue;
                }
                if (std::string_view(rule.firstArg) == "*" || std::string_view(rule.firstArg) == words[1])
                {
                    return rule.verbClass;
                }
            }
            return entry.verbClass;
        }

        Decision Make(Verdict verdict, VerbClass verbClass, std::string verb, std::string reason)
        {
            Decision decision;
            decision.verdict     = verdict;
            decision.ruleVerdict = verdict;
            decision.verbClass   = verbClass;
            decision.verb        = std::move(verb);
            decision.reason      = std::move(reason);
            return decision;
        }

        std::string UtcText(RSGuard::Clock::time_point time)
        {
            const std::time_t seconds = RSGuard::Clock::to_time_t(time);
            std::tm           parts{};
#ifdef _WIN32
            gmtime_s(&parts, &seconds);
#else
            gmtime_r(&seconds, &parts);
#endif
            char text[32];
            std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
            return text;
        }

        void AppendJsonString(std::string& out, std::string_view text)
        {
            out += '"';
            for (const char letter : text)
            {
                switch (letter)
                {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (static_cast<unsigned char>(letter) < 0x20)
                    {
                        char escaped[8];
                        std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(letter));
                        out += escaped;
                    }
                    else
                    {
                        out += letter;
                    }
                }
            }
            out += '"';
        }
    }

    std::string_view VerdictName(Verdict verdict)
    {
        switch (verdict)
        {
        case Verdict::Allow: return "allow";
        case Verdict::Ask: return "ask";
        case Verdict::Refuse: return "refuse";
        }
        return "refuse";
    }

    Decision Evaluate(std::string_view client, std::string_view line, const MachineState& state)
    {
        if (line.find_first_of(std::string_view("\r\n\0", 3)) != std::string_view::npos)
        {
            return Make(Verdict::Refuse, VerbClass::Refuse, {}, "line contains CR, LF or NUL");
        }
        const std::vector<std::string_view> words = SplitWords(line);
        if (words.empty())
        {
            return Make(Verdict::Refuse, VerbClass::Refuse, {}, "empty command");
        }

        const std::string verb(words[0]);
        const VerbEntry*  entry = FindVerb(verb);
        if (entry == nullptr)
        {
            return Make(Verdict::Refuse, VerbClass::Refuse, verb, "unknown verb");
        }

        // Class: by argument rule, or by the axis command word.
        VerbClass   verbClass  = ClassWithArguments(*entry, words);
        std::string axisName;
        if (entry->isAxisCommand)
        {
            const AxisCommandEntry* command = words.size() >= 3 ? FindAxisCommand(words[2]) : nullptr;
            if (command == nullptr)
            {
                return Make(Verdict::Refuse, VerbClass::Refuse, verb, "unknown or missing axis command");
            }
            verbClass = command->verbClass;
            axisName  = std::string(words[1]);
        }
        else if (entry->namesAxis && words.size() >= 2)
        {
            axisName = std::string(words[1]);
        }

        // Stop is never held back, and needs no name.
        if (verbClass == VerbClass::Stop)
        {
            return Make(Verdict::Allow, verbClass, verb, "stop is always allowed");
        }
        if (client.empty() && verbClass != VerbClass::Read)
        {
            return Make(Verdict::Refuse, verbClass, verb, "unnamed caller: read only (send hello <client> first)");
        }
        if (entry->checksPaths)
        {
            if (std::string problem = PathProblem(words, state); !problem.empty())
            {
                return Make(Verdict::Refuse, verbClass, verb, problem);
            }
        }

        const bool simulated = !axisName.empty() && state.isAxisSimulated ? state.isAxisSimulated(axisName)
                                                                            : state.globalSimulation;
        switch (verbClass)
        {
        case VerbClass::Read:
        case VerbClass::View:
            return Make(Verdict::Allow, verbClass, verb, std::string(ClassName(verbClass)));
        case VerbClass::SimElseAsk:
            return simulated ? Make(Verdict::Allow, verbClass, verb, "simulation")
                             : Make(Verdict::Ask, verbClass, verb, "real machine: a person approves at the machine");
        case VerbClass::ProcessEdit:
            if (state.executionActive)
            {
                return Make(Verdict::Refuse, verbClass, verb, "a process is running");
            }
            return simulated ? Make(Verdict::Allow, verbClass, verb, "simulation")
                             : Make(Verdict::Ask, verbClass, verb, "real machine: a person approves at the machine");
        case VerbClass::Ask:
            return Make(Verdict::Ask, verbClass, verb, "always approved at the machine");
        case VerbClass::Motion:
            if (simulated)
            {
                return Make(Verdict::Allow, verbClass, verb, "simulation");
            }
            return state.armed ? Make(Verdict::Allow, verbClass, verb, "armed at the machine")
                               : Make(Verdict::Refuse, verbClass, verb, "motion on a real machine needs arming at the machine");
        case VerbClass::Stop:
            break; // handled above
        case VerbClass::Refuse:
            return Make(Verdict::Refuse, verbClass, verb, "refused by the verb table");
        }
        return Make(Verdict::Refuse, verbClass, verb, "refused");
    }

    std::string ToJsonLine(const GuardRecord& record)
    {
        std::string line = "{";
        const std::pair<const char*, const std::string*> fields[] = {
            { "time", &record.time },       { "kind", nullptr },           { "client", &record.client },
            { "line", &record.line },       { "verb", &record.verb },      { "class", &record.verbClass },
            { "rule", &record.ruleVerdict }, { "verdict", &record.verdict }, { "reason", &record.reason },
            { "mode", &record.mode },       { "table", &record.table },
        };
        bool first = true;
        for (const auto& [key, value] : fields)
        {
            if (!first)
            {
                line += ',';
            }
            first = false;
            AppendJsonString(line, key);
            line += ':';
            AppendJsonString(line, value ? std::string_view(*value) : std::string_view("rsguard"));
        }
        line += '}';
        return line;
    }

    RSGuard::RSGuard(Options options)
        : m_options(options)
        , m_clock([] { return Clock::now(); })
    {
    }

    void RSGuard::SetSink(std::function<void(const GuardRecord&)> sink)
    {
        const std::scoped_lock lock(m_mutex);
        m_sink = std::move(sink);
    }

    void RSGuard::SetClock(std::function<Clock::time_point()> clock)
    {
        const std::scoped_lock lock(m_mutex);
        m_clock = std::move(clock);
    }

    void RSGuard::SetMode(GuardMode mode)
    {
        const std::scoped_lock lock(m_mutex);
        m_options.mode = mode;
    }

    void RSGuard::DropExpired(Clock::time_point now)
    {
        std::erase_if(m_approvals, [now](const Approval& approval) { return approval.until <= now; });
    }

    Decision RSGuard::Check(std::string_view client, std::string_view line, const MachineState& state)
    {
        Decision decision = Evaluate(client, line, state);

        const std::scoped_lock lock(m_mutex);
        const auto             now = m_clock();
        DropExpired(now);

        if (decision.ruleVerdict == Verdict::Ask && m_options.mode == GuardMode::Enforce)
        {
            auto matching = std::find_if(m_approvals.begin(), m_approvals.end(), [&](const Approval& approval) {
                return approval.request.client == client && approval.request.line == line;
            });
            if (matching != m_approvals.end() && matching->approved)
            {
                decision.verdict = Verdict::Allow; // allowed once
                decision.reason  = "approved at the machine (#" + std::to_string(matching->request.id) + ")";
                m_approvals.erase(matching);
            }
            else if (matching != m_approvals.end())
            {
                decision.approvalId = matching->request.id;
            }
            else
            {
                Approval approval;
                approval.request = { m_nextApprovalId++, std::string(client), std::string(line), decision.reason };
                approval.until   = now + m_options.approvalLifetime;
                decision.approvalId = approval.request.id;
                m_approvals.push_back(std::move(approval));
            }
        }

        if (m_options.mode == GuardMode::LogOnly)
        {
            decision.verdict = Verdict::Allow;
        }
        if (decision.verdict == Verdict::Refuse)
        {
            m_lastRefusal = now;
        }
        Record(decision, client, line, now);
        return decision;
    }

    void RSGuard::Record(const Decision& decision, std::string_view client, std::string_view line,
                         Clock::time_point now)
    {
        GuardRecord record;
        record.time        = UtcText(now);
        record.client      = client.empty() ? "(unnamed)" : std::string(client);
        record.line        = std::string(line.substr(0, MaxLoggedLine));
        record.verb        = decision.verb;
        record.verbClass   = std::string(ClassName(decision.verbClass));
        record.ruleVerdict = std::string(VerdictName(decision.ruleVerdict));
        record.verdict     = std::string(VerdictName(decision.verdict));
        record.reason      = decision.reason;
        record.mode        = m_options.mode == GuardMode::LogOnly ? "log-only" : "enforce";
        record.table       = std::string(TableSource());

        std::string shortLine = record.time.substr(11, 8) + "  " + record.client + "  " +
                                std::string(line.substr(0, 60)) + "  -> " + record.ruleVerdict;
        m_recentLines.push_back(std::move(shortLine));
        while (m_recentLines.size() > m_options.recentLineCount)
        {
            m_recentLines.pop_front();
        }
        if (m_sink)
        {
            m_sink(record);
        }
    }

    std::string RSGuard::ReplyText(const Decision& decision)
    {
        switch (decision.verdict)
        {
        case Verdict::Allow:
            return {};
        case Verdict::Ask:
            return ("err refused: needs approval at the machine (#" + std::to_string(decision.approvalId) +
                    "); retry after approval");
        case Verdict::Refuse:
            return ("err refused: " + decision.reason);
        }
        return "err refused";
    }

    std::vector<PendingApproval> RSGuard::Pending() const
    {
        const std::scoped_lock       lock(m_mutex);
        std::vector<PendingApproval> pending;
        const auto                   now = m_clock();
        for (const Approval& approval : m_approvals)
        {
            if (!approval.approved && approval.until > now)
            {
                pending.push_back(approval.request);
            }
        }
        return pending;
    }

    bool RSGuard::Approve(std::uint64_t id)
    {
        const std::scoped_lock lock(m_mutex);
        const auto             now = m_clock();
        DropExpired(now);
        for (Approval& approval : m_approvals)
        {
            if (approval.request.id == id && !approval.approved)
            {
                approval.approved = true;
                approval.until    = now + m_options.approvalLifetime; // the retry must come soon
                return true;
            }
        }
        return false;
    }

    bool RSGuard::Reject(std::uint64_t id)
    {
        const std::scoped_lock lock(m_mutex);
        return std::erase_if(m_approvals, [id](const Approval& approval) { return approval.request.id == id; }) > 0;
    }

    LightState RSGuard::Light(bool connected, bool armed) const
    {
        const std::scoped_lock lock(m_mutex);
        const auto             now = m_clock();

        LightState state;
        state.recentLines.assign(m_recentLines.begin(), m_recentLines.end());
        const bool waiting = std::any_of(m_approvals.begin(), m_approvals.end(), [now](const Approval& approval) {
            return !approval.approved && approval.until > now;
        });
        const bool refusedLately = m_lastRefusal != Clock::time_point{} && now - m_lastRefusal < m_options.redAfterRefusal;

        if (!connected)
        {
            state.colour   = LightColour::Red;
            state.headline = "Remote control not connected";
        }
        else if (refusedLately)
        {
            state.colour   = LightColour::Red;
            state.headline = "A remote command was refused";
        }
        else if (waiting || armed)
        {
            state.colour   = LightColour::Yellow;
            state.headline = waiting ? "A remote command waits for approval" : "Remote motion is armed";
        }
        else
        {
            state.colour   = LightColour::Green;
            state.headline = m_options.mode == GuardMode::LogOnly ? "Guarded (log only)" : "Guarded";
        }
        return state;
    }
}
