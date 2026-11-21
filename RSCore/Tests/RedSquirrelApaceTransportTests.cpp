#include <gtest/gtest.h>

#include <atomic>
#include <functional>
#include <optional>
#include <thread>

#include "RedSquirrelApaceSocket.h"
#include "RedSquirrelApaceTransport.h"

using namespace redsquirrel;
using namespace std::chrono_literals;

namespace
{
	// A listener on a free loopback port that answers each line through a function; no answer means silence.
	class LineServer
	{
	public:
		using Answer = std::function<std::optional<std::string>(const std::string& line)>;

		explicit LineServer(Answer answerFunction) : answer(std::move(answerFunction))
		{
			std::string error;
			listener = apacesocket::ListenLoopback(port, error);
			worker = std::thread([this] { Serve(); });
		}

		~LineServer()
		{
			stop = true;
			worker.join();
			apacesocket::CloseHandle(listener);
		}

		int Port() const { return port; }
		int Connections() const { return connections; }

	private:
		void Serve()
		{
			while (!stop)
			{
				const apacesocket::Handle client = apacesocket::AcceptOne(listener, 20ms);
				if (client == apacesocket::kNoHandle)
					continue;
				++connections;
				std::string received;
				while (!stop)
				{
					const apacesocket::Received state = apacesocket::ReceiveSome(client, received, 20ms);
					if (state == apacesocket::Received::Closed || state == apacesocket::Received::Failed)
						break;
					std::size_t lineEnd = received.find('\n');
					for (; lineEnd != std::string::npos; lineEnd = received.find('\n'))
					{
						const std::optional<std::string> reply = answer(received.substr(0, lineEnd));
						received.erase(0, lineEnd + 1);
						std::string error;
						if (reply)
							apacesocket::SendAll(client, *reply, apacesocket::Clock::now() + 2s, error);
					}
				}
				apacesocket::CloseHandle(client);
			}
		}

		Answer answer;
		int port = 0;
		apacesocket::Handle listener = apacesocket::kNoHandle;
		std::atomic<bool> stop{ false };
		std::atomic<int> connections{ 0 };
		std::thread worker;
	};

	std::string Framed(const std::string& text) { return (text + std::string(kApaceEndMarker)); }
}

TEST(RedSquirrelApaceTransport, ALineIsRefusedWhenEmptyBrokenOrTooLong)
{
	EXPECT_TRUE(CheckApaceLine("ping").empty());
	EXPECT_FALSE(CheckApaceLine("").empty());
	EXPECT_FALSE(CheckApaceLine("ping\nquit").empty());
	EXPECT_FALSE(CheckApaceLine("ping\r").empty());
	EXPECT_TRUE(CheckApaceLine(std::string(kApaceLineLimit - 1, 'a')).empty());
	EXPECT_FALSE(CheckApaceLine(std::string(kApaceLineLimit, 'a')).empty());
}

TEST(RedSquirrelApaceTransport, AReplyEndsAtTheMarkerAndTheRestStays)
{
	std::string received = "ok first";
	std::string reply;
	EXPECT_FALSE(TakeApaceReply(received, reply));
	received += "\n<<END>>\nok sec";
	ASSERT_TRUE(TakeApaceReply(received, reply));
	EXPECT_EQ(reply, "ok first");
	EXPECT_EQ(received, "ok sec");
	EXPECT_FALSE(TakeApaceReply(received, reply));
}

TEST(RedSquirrelApaceTransport, TheScriptedTransportRemembersWhatWasSentAndRefusesBadLines)
{
	ScriptedApaceTransport transport([](const std::string& line)
	{
		ApaceReply reply;
		reply.arrived = true;
		reply.text = "ok " + line;
		return reply;
	});
	EXPECT_EQ(transport.Exchange("ping", 1s).text, "ok ping");
	EXPECT_FALSE(transport.Exchange("two\nlines", 1s).arrived);
	ASSERT_EQ(transport.Sent().size(), 1u);
	EXPECT_EQ(transport.Sent().front(), "ping");
}

TEST(RedSquirrelApaceTransport, TcpSendsALineAndReadsToTheEndMarker)
{
	LineServer server([](const std::string& line) { return std::optional<std::string>(Framed("ok " + line)); });
	const std::unique_ptr<ApaceTransport> transport = MakeApaceTcpTransport(server.Port());
	const ApaceReply first = transport->Exchange("ping", 2s);
	ASSERT_TRUE(first.arrived) << first.error;
	EXPECT_EQ(first.text, "ok ping");
	EXPECT_EQ(transport->Exchange("process.list", 2s).text, "ok process.list");
	EXPECT_EQ(server.Connections(), 1);   // one connection is kept
}

TEST(RedSquirrelApaceTransport, TcpWritesALongLineCompletelyAndReadsALongReply)
{
	LineServer server([](const std::string& line) { return std::optional<std::string>(Framed("ok " + std::to_string(line.size()) + " " + std::string(300000, 'r'))); });
	const std::unique_ptr<ApaceTransport> transport = MakeApaceTcpTransport(server.Port());
	const std::string line(kApaceLineLimit - 1, 'a');
	const ApaceReply reply = transport->Exchange(line, 5s);
	ASSERT_TRUE(reply.arrived) << reply.error;
	EXPECT_EQ(reply.text.rfind("ok " + std::to_string(line.size()) + " ", 0), 0u);
	EXPECT_GT(reply.text.size(), 300000u);
}

TEST(RedSquirrelApaceTransport, TcpSaysNotConnectedWhenNothingListens)
{
	int port = 0;
	{
		LineServer closedAgain([](const std::string&) { return std::optional<std::string>(); });
		port = closedAgain.Port();
	}
	const std::unique_ptr<ApaceTransport> transport = MakeApaceTcpTransport(port);
	const ApaceReply reply = transport->Exchange("ping", 500ms);
	EXPECT_FALSE(reply.arrived);
	EXPECT_EQ(reply.error.rfind("not connected", 0), 0u) << reply.error;
}

TEST(RedSquirrelApaceTransport, TcpTimesOutOnSilenceAndConnectsAgainForTheNextRequest)
{
	std::atomic<bool> silent{ true };
	LineServer server([&silent](const std::string& line)
	{
		return (silent ? std::optional<std::string>() : std::optional<std::string>(Framed("ok " + line)));
	});
	const std::unique_ptr<ApaceTransport> transport = MakeApaceTcpTransport(server.Port());
	const ApaceReply lost = transport->Exchange("process.run DemoRun", 150ms);
	EXPECT_FALSE(lost.arrived);
	EXPECT_EQ(lost.error, "timeout");
	silent = false;
	const ApaceReply next = transport->Exchange("ping", 2s);
	ASSERT_TRUE(next.arrived) << next.error;
	EXPECT_EQ(next.text, "ok ping");   // not a late answer to the lost request
	EXPECT_EQ(server.Connections(), 2);
}

TEST(RedSquirrelApaceTransport, ThePortComesFromTheDefaultWhenTheVariableIsNotAPort)
{
	EXPECT_GE(ApacePortFromEnvironment(), 1);
	EXPECT_LE(ApacePortFromEnvironment(), 65535);
}
