#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <thread>

#include "RedSquirrelFakeLlama.h"
#include "RedSquirrelLocalModelManager.h"
#include "RedSquirrelRecordedTransport.h"

using namespace redsquirrel;

namespace
{
	// A manager on its own hub with the in-process stand-in, quick enough for a test.
	struct Rig
	{
		explicit Rig(FakeLlamaServer::Options server = { 30, 5 }, LocalModelOptions options = Quick())
			: stand(std::make_shared<FakeLlamaServer>(server)),
			  manager(hub, [this] { return MakeFakeLlamaBackend(stand); }, MakeFakeLlamaTransport(stand), options)
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_manager_" + std::to_string(counter++));
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder);
			std::ofstream(folder / "llama-server") << "x";
			std::ofstream(folder / "a.gguf") << "weights";
			std::ofstream(folder / "b.gguf") << "weights";
			settings.program = folder / "llama-server";
			settings.model = folder / "a.gguf";
			settings.port = 18181;
		}
		~Rig() { manager.Stop(); hub.WaitForIdle(5.0); std::filesystem::remove_all(folder); }

		static LocalModelOptions Quick()
		{
			LocalModelOptions options;
			options.healthSeconds = 0.05;
			options.watchSeconds = 0.02;
			options.loadSeconds = 5.0;
			return options;
		}

		static inline int counter = 0;
		TaskHub hub;
		std::shared_ptr<FakeLlamaServer> stand;
		LocalModelManager manager;
		std::filesystem::path folder;
		LocalModelSettings settings;
	};
}

TEST(LocalModelManager, OnlyThisPcIsAnAddress)
{
	EXPECT_TRUE(IsLoopbackUrl("http://127.0.0.1:8080/v1"));
	EXPECT_TRUE(IsLoopbackUrl("http://localhost/health"));
	EXPECT_TRUE(IsLoopbackUrl("http://LOCALHOST:9/x"));
	EXPECT_FALSE(IsLoopbackUrl("http://10.0.0.5:8080/v1"));
	EXPECT_FALSE(IsLoopbackUrl("https://api.example.com/v1"));
	EXPECT_FALSE(IsLoopbackUrl("http://127.0.0.1.example.com/v1"));
	EXPECT_FALSE(IsLoopbackUrl("http://127.0.0.1@example.com/v1"));
	EXPECT_FALSE(IsLoopbackUrl("http://[::1]:8080/v1"));
	EXPECT_FALSE(IsLoopbackUrl("ftp://127.0.0.1/x"));
	EXPECT_FALSE(IsLoopbackUrl("127.0.0.1:8080"));

	// A request to another address never reaches the transport underneath.
	auto recorded = std::make_shared<RecordedTransport>();
	LoopbackOnlyTransport guard(recorded);
	HttpRequest request;
	request.url = "https://api.example.com/v1/chat/completions";
	const HttpResponse refused = guard.Post(request, nullptr, nullptr);
	EXPECT_NE(refused.error.find("Refused"), std::string::npos);
	EXPECT_TRUE(recorded->Requests().empty());
	request.url = "http://127.0.0.1:8080/health";
	recorded->Queue({ 200, "ok", {}, {} });
	EXPECT_EQ(guard.Post(request, nullptr, nullptr).status, 200);
	EXPECT_EQ(recorded->Requests().size(), 1u);
}

TEST(LocalModelManager, ARemoteHostIsRefusedAtStart)
{
	Rig rig;
	rig.settings.host = "10.1.2.3";
	rig.manager.Start(rig.settings);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Failed, 5.0));
	EXPECT_NE(rig.manager.Message().find("Refused"), std::string::npos);
	EXPECT_EQ(rig.stand->requests.load(), 0);
	EXPECT_EQ(rig.manager.StateJson().value("model_network", ""), "no");
}

TEST(LocalModelManager, StartsOnTheBackgroundLaneAndBecomesReadyWhenHealthAnswers)
{
	Rig rig({ 150, 5 });
	rig.manager.Start(rig.settings);
	EXPECT_EQ(rig.manager.State(), LocalModelManager::Status::Starting);
	EXPECT_EQ(rig.manager.Message(), "Loading the model...");
	rig.manager.Start(rig.settings);   // a second Start while loading is ignored
	TaskInfo info;
	bool onBackground = false;
	for (const TaskInfo& task : rig.hub.Snapshot().active)
		onBackground |= (task.kind == TaskKind::Model && task.lane == TaskLane::Background);
	EXPECT_TRUE(onBackground);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	EXPECT_EQ(rig.manager.ModelName(), "a.gguf");
	EXPECT_EQ(rig.manager.Restarts(), 0);
	EXPECT_EQ(rig.manager.Message(), "");
	rig.manager.Stop();
	EXPECT_EQ(rig.manager.State(), LocalModelManager::Status::Stopped);   // at once
}

TEST(LocalModelManager, ABrokenSetupSaysWhatIsMissing)
{
	Rig rig;
	rig.settings.model = rig.folder / "missing.gguf";
	rig.manager.Start(rig.settings);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Failed, 5.0));
	EXPECT_NE(rig.manager.Message().find("No model file at"), std::string::npos);
	EXPECT_EQ(PlainStartError("llama-server stopped: bind: Address already in use", 8080), "Port 8080 is busy (another program listens there)");
	EXPECT_EQ(PlainStartError("llama-server stopped: out of memory", 8080), "The model did not load: out of memory");
	EXPECT_EQ(PlainStartError("No llama-server at C:/x; build it", 8080), "llama-server not found at C:/x; build it");
}

TEST(LocalModelManager, ACrashIsRestartedOnceWithAMessageThenStaysStopped)
{
	Rig rig;
	rig.manager.Start(rig.settings);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	rig.manager.Crash();
	// Starting again (the restart), then Ready with the note and the count.
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (rig.manager.Restarts() == 0 && std::chrono::steady_clock::now() < until)
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	EXPECT_EQ(rig.manager.Restarts(), 1);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	EXPECT_EQ(rig.manager.Message(), "The model stopped and was restarted.");
	EXPECT_TRUE(rig.manager.Ask("what does llama_decode do", nullptr, nullptr).error.empty());   // and answers again

	rig.manager.Crash();   // a second crash inside five minutes
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Failed, 5.0));
	EXPECT_EQ(rig.manager.Message(), "The model stopped again. Start it by hand.");
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	EXPECT_EQ(rig.manager.State(), LocalModelManager::Status::Failed);   // no loop
	EXPECT_EQ(rig.manager.Restarts(), 1);

	rig.manager.Start(rig.settings);   // by hand: the count starts again
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	EXPECT_EQ(rig.manager.Restarts(), 0);
}

TEST(LocalModelManager, ACrashOutsideTheWindowIsRestartedAgain)
{
	LocalModelOptions options = Rig::Quick();
	options.restartWindowSeconds = 0.0;   // every crash is the first in its window
	Rig rig({ 30, 5 }, options);
	rig.manager.Start(rig.settings);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	for (int crash = 1; crash <= 2; ++crash)
	{
		rig.manager.Crash();
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while (rig.manager.Restarts() < crash && std::chrono::steady_clock::now() < until)
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	}
	EXPECT_EQ(rig.manager.Restarts(), 2);
}

TEST(LocalModelManager, ACrashRightAfterEveryRestartIsHandledEachTime)
{
	LocalModelOptions options = Rig::Quick();
	options.restartWindowSeconds = 0.0;
	options.watchSeconds = 0.001;
	Rig rig({ 0, 5 }, options);
	rig.manager.Start(rig.settings);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	for (int crash = 1; crash <= 50; ++crash)
	{
		rig.manager.Crash();   // the moment Ready shows: the count and the status must agree by then
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while (rig.manager.Restarts() < crash && std::chrono::steady_clock::now() < until)
			std::this_thread::yield();
		ASSERT_EQ(rig.manager.Restarts(), crash);
		ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	}
	EXPECT_EQ(rig.manager.Restarts(), 50);
}

TEST(LocalModelManager, OneModelAtATime)
{
	Rig rig;
	rig.manager.Start(rig.settings);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	LocalModelSettings other = rig.settings;
	other.model = rig.folder / "b.gguf";
	rig.manager.Start(other);   // the first one ends first
	EXPECT_EQ(rig.manager.State(), LocalModelManager::Status::Starting);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	EXPECT_EQ(rig.manager.ModelName(), "b.gguf");
	EXPECT_TRUE(rig.stand->alive.load());
}

TEST(LocalModelManager, AnswersStreamWithTokensAndTime)
{
	Rig rig;
	rig.manager.Start(rig.settings);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	std::vector<std::string> pieces;
	const LocalAnswer answer = rig.manager.Ask("what does llama_decode do", [&](std::string_view piece) { pieces.emplace_back(piece); }, nullptr);
	EXPECT_TRUE(answer.error.empty()) << answer.error;
	EXPECT_FALSE(answer.stopped);
	EXPECT_EQ(answer.text, FakeLlamaServer::CannedAnswer("what does llama_decode do"));
	EXPECT_GT(pieces.size(), 10u);   // it arrived in pieces
	EXPECT_EQ(answer.tokens, static_cast<int>(pieces.size()));
	EXPECT_GT(answer.seconds, 0.0);
	EXPECT_GT(answer.TokensPerSecond(), 0.0);
}

TEST(LocalModelManager, StopInTheMiddleKeepsThePartSoFar)
{
	Rig rig({ 30, 20 });
	rig.manager.Start(rig.settings);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	std::atomic<bool> stop{ false };
	std::atomic<int> pieces{ 0 };
	LocalAnswer answer;
	std::thread asking([&] { answer = rig.manager.Ask("explain how a batch is decoded step by step", [&](std::string_view) { ++pieces; }, &stop); });
	while (pieces.load() < 5)
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	stop = true;
	asking.join();
	EXPECT_TRUE(answer.stopped);
	EXPECT_TRUE(answer.error.empty());
	EXPECT_FALSE(answer.text.empty());
	EXPECT_LT(answer.text.size(), FakeLlamaServer::CannedAnswer("explain how a batch is decoded step by step").size());
	EXPECT_GE(answer.tokens, 5);
	EXPECT_EQ(rig.manager.State(), LocalModelManager::Status::Ready);   // the model stays up
}

TEST(LocalModelManager, WithTheModelOffTheRulesAnswerAndSayWhy)
{
	Rig rig;
	const AnswerChoice off = ChooseAnswerSource("local", rig.manager.State());
	EXPECT_FALSE(off.local);
	EXPECT_EQ(off.note, "Answered by rules (the local model is off)");
	EXPECT_FALSE(rig.manager.Ask("what does llama_decode do", nullptr, nullptr).error.empty());   // never a quiet failure

	rig.manager.Start(rig.settings);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	EXPECT_TRUE(ChooseAnswerSource("local", rig.manager.State()).local);
	const AnswerChoice chosen = ChooseAnswerSource("rules", rig.manager.State());
	EXPECT_FALSE(chosen.local);
	EXPECT_NE(chosen.note.find("Answered by rules"), std::string::npos);
	const AnswerChoice failed = ChooseAnswerSource("local", LocalModelManager::Status::Failed, "The model stopped again. Start it by hand.");
	EXPECT_NE(failed.note.find("the local model is off: The model stopped again"), std::string::npos);
}

namespace
{
	// The stand-in backend, except that Alive() throws as many times as it is told to (the watcher is its only caller here).
	class ThrowingAliveBackend : public LocalModelBackend
	{
	public:
		ThrowingAliveBackend(std::unique_ptr<LocalModelBackend> inner, std::shared_ptr<std::atomic<int>> throwsLeft)
			: inner(std::move(inner)), throwsLeft(std::move(throwsLeft)) {}
		bool Start(const LocalModelSettings& settings, std::string& error, const std::atomic<bool>& cancel) override { return inner->Start(settings, error, cancel); }
		void Stop() override { inner->Stop(); }
		bool Alive() const override
		{
			if (throwsLeft->load() > 0)
			{
				--*throwsLeft;
				throw std::runtime_error("the process check broke");
			}
			return inner->Alive();
		}
		void Crash() override { inner->Crash(); }

	private:
		std::unique_ptr<LocalModelBackend> inner;
		std::shared_ptr<std::atomic<int>> throwsLeft;
	};
}

// The watcher thread looks at the process every watchSeconds; a throw there used to end the process. Now the look is lost,
// a line is logged, and the watcher still notices a real crash afterwards (and restarts the model).
TEST(LocalModelManager, TheWatcherSurvivesABackendThatThrowsWhenItIsLookedAt)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_manager_throwing_alive";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);
	std::ofstream(folder / "llama-server") << "x";
	std::ofstream(folder / "a.gguf") << "weights";
	LocalModelSettings settings;
	settings.program = folder / "llama-server";
	settings.model = folder / "a.gguf";
	settings.port = 18181;
	LocalModelOptions options;
	options.healthSeconds = 0.05;
	options.watchSeconds = 0.02;
	options.loadSeconds = 5.0;
	TaskHub hub;
	const auto stand = std::make_shared<FakeLlamaServer>(FakeLlamaServer::Options{ 30, 5 });
	const auto throwsLeft = std::make_shared<std::atomic<int>>(0);
	{
		LocalModelManager manager(hub, [&]
		{
			return std::unique_ptr<LocalModelBackend>(new ThrowingAliveBackend(MakeFakeLlamaBackend(stand), throwsLeft));
		}, MakeFakeLlamaTransport(stand), options);
		manager.Start(settings);
		ASSERT_TRUE(manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
		*throwsLeft = 3;
		for (int waited = 0; throwsLeft->load() > 0 && waited < 2000; ++waited)
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		EXPECT_EQ(throwsLeft->load(), 0);   // the watcher looked three times and met the throw each time
		EXPECT_EQ(manager.State(), LocalModelManager::Status::Ready);
		manager.Crash();
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while (manager.Restarts() == 0 && std::chrono::steady_clock::now() < until)
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		EXPECT_EQ(manager.Restarts(), 1);   // the same watcher thread saw the crash
		EXPECT_TRUE(manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
		manager.Stop();
	}
	hub.WaitForIdle(5.0);
	std::filesystem::remove_all(folder);
}
