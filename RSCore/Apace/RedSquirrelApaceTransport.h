#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace redsquirrel
{
	// The APACE link: how RedSquirrel talks to a running APACE over APACE's own remote-control line protocol.
	// One request is one line; a reply is text followed by the end marker. There are no events: a client polls.
	//
	// Everything in RSCore/Apace is its own library (RedSquirrelApaceLink). RedSquirrel links it only when the build
	// option REDSQUIRREL_WITH_APACE_LINK is ON, so the offline build holds no socket code.
	inline constexpr std::size_t kApaceLineLimit = 64 * 1024;          // a request line, as APACE reads it
	inline constexpr std::size_t kApaceReplyLimit = 4 * 1024 * 1024;   // a reply larger than this is not a reply
	inline constexpr std::string_view kApaceEndMarker = "\n<<END>>\n";
	inline constexpr int kApaceDefaultPort = 8790;

	struct ApaceReply
	{
		bool arrived = false;   // false: nothing is known about what APACE did with the request
		std::string text;       // without the end marker
		std::string error;      // why nothing arrived: "timeout", "not connected: ...", "connection closed"
	};

	class ApaceTransport
	{
	public:
		virtual ~ApaceTransport() = default;
		// Sends one line and waits for its reply. Blocks: never call it on the UI thread.
		virtual ApaceReply Exchange(const std::string& line, std::chrono::milliseconds timeout) = 0;
		virtual void Close() = 0;
	};

	// Empty when the line may be sent, otherwise the reason (empty, holds a line break, too long).
	std::string CheckApaceLine(std::string_view line);

	// Takes the first complete reply out of what has arrived so far; false while the end marker is missing.
	bool TakeApaceReply(std::string& received, std::string& reply);

	// The port APACE listens on: APACE_REMOTE_CONTROL_PORT when it is a valid port, else the default.
	int ApacePortFromEnvironment();

	// For unit tests: answers from a function, in memory, and remembers what was sent.
	class ScriptedApaceTransport : public ApaceTransport
	{
	public:
		using Answer = std::function<ApaceReply(const std::string& line)>;
		explicit ScriptedApaceTransport(Answer answerFunction) : answer(std::move(answerFunction)) {}
		ApaceReply Exchange(const std::string& line, std::chrono::milliseconds timeout) override;
		void Close() override { closed = true; }
		const std::vector<std::string>& Sent() const { return sent; }
		bool Closed() const { return closed; }

	private:
		Answer answer;
		std::vector<std::string> sent;
		bool closed = false;
	};

	// TCP to 127.0.0.1 only. Connects on the first Exchange and again after any failure; after a timeout the
	// connection is dropped, because a late reply would be read as the answer to the next request.
	std::unique_ptr<ApaceTransport> MakeApaceTcpTransport(int port);
}
