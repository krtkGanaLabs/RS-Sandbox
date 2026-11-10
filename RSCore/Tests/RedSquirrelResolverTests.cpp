#include <gtest/gtest.h>

#include <algorithm>
#include <string>

#include "RedSquirrelCppParser.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelFactsCodec.h"
#include "RedSquirrelResolver.h"

using namespace redsquirrel;

namespace
{
	// Parses a few in-memory files and resolves them together, as an index run would.
	class Repository
	{
	public:
		void Add(const std::string& relPath, const std::string& source)
		{
			CppParser parser;
			files.push_back(parser.Parse(relPath, source, LanguageFor(relPath)));
			fileIds[relPath] = FileId("repo", relPath);
		}

		ResolvedGraph Resolve() const
		{
			std::vector<const ParsedFile*> pointers;
			for (const ParsedFile& file : files)
				pointers.push_back(&file);
			return Resolver::Resolve(pointers, fileIds);
		}

		std::string Id(const std::string& relPath, const std::string& qualifiedName) const
		{
			for (const ParsedFile& file : files)
				if (file.relPath == relPath)
					for (const SymbolInfo& symbol : file.symbols)
						if (symbol.qualifiedName == qualifiedName)
							return SymbolId(fileIds.at(relPath), qualifiedName, SymbolKindName(symbol.kind), symbol.span.startLine);
			return "missing " + qualifiedName;
		}

		std::vector<ParsedFile> files;
		std::unordered_map<std::string, std::string> fileIds;
	};

	const GraphEdge* FindEdge(const ResolvedGraph& graph, const std::string& type, const std::string& source, const std::string& target)
	{
		const auto found = std::find_if(graph.edges.begin(), graph.edges.end(), [&](const GraphEdge& edge)
			{ return edge.type == type && edge.sourceId == source && edge.targetId == target; });
		return found == graph.edges.end() ? nullptr : &*found;
	}

	Repository Sample()
	{
		Repository repository;
		repository.Add("core/transport.h", "namespace net { class Transport { public: virtual void Send(int size); }; }\n");
		repository.Add("core/session.h",
			"#include \"core/transport.h\"\n"
			"namespace net {\n"
			"class SessionManager : public Transport {\n"
			"public:\n"
			"    void Reconnect();\n"
			"    void Retry(int attempts, int delay = 0);\n"
			"    Transport* peer_;\n"
			"};\n"
			"}\n");
		repository.Add("core/session.cpp",
			"#include \"Core/Session.h\"\n"
			"#include <vector>\n"
			"namespace net {\n"
			"void SessionManager::Reconnect() {\n"
			"    peer_->Send(4);\n"
			"    Retry(3);\n"
			"    std::printf(\"x\");\n"
			"}\n"
			"void SessionManager::Retry(int attempts, int delay) {}\n"
			"}\n");
		repository.Add("core/transport.cpp", "namespace net { void Transport::Send(int size) {} }\n");
		return repository;
	}
}

TEST(RedSquirrelResolver, IncludesFindTheIndexedFileWhateverTheCase)
{
	const Repository repository = Sample();
	const ResolvedGraph graph = repository.Resolve();
	EXPECT_NE(FindEdge(graph, EdgeType::kIncludes, repository.fileIds.at("core/session.cpp"), repository.fileIds.at("core/session.h")), nullptr);
	EXPECT_NE(FindEdge(graph, EdgeType::kIncludes, repository.fileIds.at("core/session.h"), repository.fileIds.at("core/transport.h")), nullptr);
}

TEST(RedSquirrelResolver, APrecompiledHeaderIsNoDependency)
{
	Repository repository;
	repository.Add("src/pch.h", "#include \"core/axis.h\"\n");
	repository.Add("src/core/axis.h", "class Axis { public: void Home(); };\n");
	repository.Add("src/motion.cpp", "#include \"pch.h\"\nvoid Run(Axis& axis) { axis.Home(); }\n");
	const ResolvedGraph graph = repository.Resolve();
	EXPECT_EQ(FindEdge(graph, EdgeType::kIncludes, repository.fileIds.at("src/motion.cpp"), repository.fileIds.at("src/pch.h")), nullptr);
	EXPECT_NE(FindEdge(graph, EdgeType::kIncludes, repository.fileIds.at("src/pch.h"), repository.fileIds.at("src/core/axis.h")), nullptr);
}

TEST(RedSquirrelResolver, BaseClassesResolveInsideTheirNamespace)
{
	const Repository repository = Sample();
	const ResolvedGraph graph = repository.Resolve();
	const GraphEdge* edge = FindEdge(graph, EdgeType::kInherits,
		repository.Id("core/session.h", "net::SessionManager"), repository.Id("core/transport.h", "net::Transport"));
	ASSERT_NE(edge, nullptr);
	EXPECT_DOUBLE_EQ(edge->confidence, 1.0);
}

TEST(RedSquirrelResolver, CallsCarryTheRuleThatResolvedThem)
{
	const Repository repository = Sample();
	const ResolvedGraph graph = repository.Resolve();
	const std::string reconnect = repository.Id("core/session.cpp", "net::SessionManager::Reconnect");
	const GraphEdge* send = FindEdge(graph, EdgeType::kCalls, reconnect, repository.Id("core/transport.cpp", "net::Transport::Send"));
	ASSERT_NE(send, nullptr);
	EXPECT_EQ(send->resolution, "receiver_type");   // peer_ is a Transport*, a member
	EXPECT_EQ(send->line, 5);
	const GraphEdge* retry = FindEdge(graph, EdgeType::kCalls, reconnect, repository.Id("core/session.cpp", "net::SessionManager::Retry"));
	ASSERT_NE(retry, nullptr);
	EXPECT_EQ(retry->resolution, "method_of_scope");
	EXPECT_EQ(graph.unresolvedCalls, 1);            // printf is not in the repository
}

TEST(RedSquirrelResolver, ArgumentCountsSeparateOverloads)
{
	Repository repository;
	repository.Add("a.cpp",
		"void Log(int level) {}\n"
		"void Log(int level, const char* text, int extra = 0) {}\n"
		"void Run() { Log(1, \"x\"); }\n");
	repository.Add("b.cpp", "void Log(int level) {}\n");
	const ResolvedGraph graph = repository.Resolve();
	const std::string run = repository.Id("a.cpp", "Run");
	const auto calls = std::count_if(graph.edges.begin(), graph.edges.end(), [&](const GraphEdge& edge)
		{ return edge.type == EdgeType::kCalls && edge.sourceId == run; });
	ASSERT_EQ(calls, 1);
	const auto edge = std::find_if(graph.edges.begin(), graph.edges.end(), [&](const GraphEdge& found)
		{ return found.type == EdgeType::kCalls && found.sourceId == run; });
	EXPECT_EQ(edge->resolution, "same_file");   // the two-argument Log, a.cpp's own
}

TEST(RedSquirrelResolver, ParametersGiveTheReceiverItsType)
{
	Repository repository;
	repository.Add("axis.h", "class Axis { public: void Home(); };\nclass Gripper { public: void Home(); };\n");
	repository.Add("axis.cpp", "void Axis::Home() {}\nvoid Gripper::Home() {}\n");
	repository.Add("machine.cpp", "void Start(const Axis& axis) { axis.Home(); }\n");
	const ResolvedGraph graph = repository.Resolve();
	const GraphEdge* edge = FindEdge(graph, EdgeType::kCalls, repository.Id("machine.cpp", "Start"),
		repository.Id("axis.cpp", "Axis::Home"));
	ASSERT_NE(edge, nullptr);
	EXPECT_EQ(edge->resolution, "receiver_type");
}

TEST(RedSquirrelResolver, SingletonReceiversNameTheirClass)
{
	Repository repository;
	repository.Add("log.h", "class Logger { public: static Logger& Instance(); void Info(const char* text); };\n");
	repository.Add("log.cpp", "void Logger::Info(const char* text) {}\n");
	repository.Add("other.cpp", "class Other { public: void Info(const char* text); };\nvoid Other::Info(const char* text) {}\n"
		"void Start() { Logger::Instance().Info(\"up\"); }\n");
	const ResolvedGraph graph = repository.Resolve();
	const GraphEdge* edge = FindEdge(graph, EdgeType::kCalls, repository.Id("other.cpp", "Start"), repository.Id("log.cpp", "Logger::Info"));
	ASSERT_NE(edge, nullptr);
	EXPECT_EQ(edge->resolution, "receiver_class");
}

TEST(RedSquirrelResolver, ReferencesComeFromEdgesDeclarationsAndTypes)
{
	const Repository repository = Sample();
	const ResolvedGraph graph = repository.Resolve();
	const std::string transport = repository.Id("core/transport.h", "net::Transport");
	const auto kinds = [&](const std::string& symbol)
	{
		std::vector<std::string> found;
		for (const SymbolReference& reference : graph.references)
			if (reference.symbolId == symbol)
				found.push_back(reference.kind);
		std::sort(found.begin(), found.end());
		return found;
	};
	const std::vector<std::string> transportKinds = kinds(transport);
	EXPECT_NE(std::find(transportKinds.begin(), transportKinds.end(), "declaration"), transportKinds.end());
	EXPECT_NE(std::find(transportKinds.begin(), transportKinds.end(), "inherit"), transportKinds.end());
	EXPECT_NE(std::find(transportKinds.begin(), transportKinds.end(), "type"), transportKinds.end());
	const std::vector<std::string> sendKinds = kinds(repository.Id("core/transport.cpp", "net::Transport::Send"));
	EXPECT_NE(std::find(sendKinds.begin(), sendKinds.end(), "call"), sendKinds.end());
}

TEST(RedSquirrelResolver, ParsedFactsSurviveTheRoundTrip)
{
	const Repository repository = Sample();
	for (const ParsedFile& file : repository.files)
	{
		ParsedFile restored;
		ASSERT_TRUE(DecodeFacts(EncodeFacts(file), restored));
		EXPECT_EQ(EncodeFacts(restored), EncodeFacts(file));
		EXPECT_EQ(restored.callSites.size(), file.callSites.size());
	}
}

TEST(RedSquirrelResolver, CallsInInitialisersLambdasLocalObjectsAndMemberChainsResolveByType)
{
	Repository repository;
	repository.Add("axis.h", "#include <memory>\n#include <vector>\nclass Axis { public: Axis(int id); void Home(); };\n"
		"class Gripper { public: void Home(); };\nAxis* MakeAxis();\n"
		"class Machine {\n  struct Slot { std::unique_ptr<Axis> axis; };\n  Slot slot;\n  std::vector<Gripper> grippers;\npublic:\n  void Run();\n};\n");
	repository.Add("axis.cpp", "#include \"axis.h\"\nvoid Axis::Home() {}\nvoid Gripper::Home() {}\nAxis* MakeAxis() { return nullptr; }\n"
		"void Machine::Run() { slot.axis->Home(); grippers[0].Home(); }\n");
	repository.Add("start.cpp", "#include \"axis.h\"\n"
		"void Start(int id) {\n  Axis built(id);\n  built.Home();\n  auto* made = MakeAxis();\n  auto job = [&] { Gripper gripper; gripper.Home(); };\n}\n");
	repository.Add("start_test.cpp", "#include \"axis.h\"\nTEST_F(MachineTest, Homes) { Gripper gripper; gripper.Home(); }\n");
	const ResolvedGraph graph = repository.Resolve();
	const std::string axisHome = repository.Id("axis.cpp", "Axis::Home");
	const std::string gripperHome = repository.Id("axis.cpp", "Gripper::Home");

	const GraphEdge* local = FindEdge(graph, EdgeType::kCalls, repository.Id("start.cpp", "Start"), axisHome);   // "Axis built(id);"
	ASSERT_NE(local, nullptr);
	EXPECT_EQ(local->resolution, "receiver_type");
	EXPECT_NE(FindEdge(graph, EdgeType::kCalls, repository.Id("start.cpp", "Start"), repository.Id("axis.cpp", "MakeAxis")), nullptr);   // in an initialiser
	EXPECT_NE(FindEdge(graph, EdgeType::kCalls, repository.Id("start.cpp", "Start"), gripperHome), nullptr);   // in a lambda
	const GraphEdge* chain = FindEdge(graph, EdgeType::kCalls, repository.Id("axis.cpp", "Machine::Run"), axisHome);   // slot.axis->Home()
	ASSERT_NE(chain, nullptr);
	EXPECT_EQ(chain->resolution, "receiver_type");
	EXPECT_NE(FindEdge(graph, EdgeType::kCalls, repository.Id("axis.cpp", "Machine::Run"), gripperHome), nullptr);   // grippers[0].Home()
	EXPECT_NE(FindEdge(graph, EdgeType::kCalls, repository.Id("start_test.cpp", "TEST_F(MachineTest, Homes)"), gripperHome), nullptr);
}

TEST(RedSquirrelResolver, AThreadStartedThroughAMacroIsHandedOver)
{
	// APACE's shape: CREATE_THREAD(threadVar, func, ...) in a constructor, the thread function a member.
	Repository repository;
	repository.Add("multiaxis.h",
		"#include <thread>\n"
		"class MultiAxis {\n"
		"public:\n"
		"    MultiAxis();\n"
		"private:\n"
		"    void CyclicUpdateThread();\n"
		"    std::thread updateThread;\n"
		"};\n");
	repository.Add("multiaxis.cpp",
		"#include \"multiaxis.h\"\n"
		"MultiAxis::MultiAxis() {\n"
		"    CREATE_THREAD(updateThread, &MultiAxis::CyclicUpdateThread);\n"
		"}\n"
		"void MultiAxis::CyclicUpdateThread() {}\n");
	const ResolvedGraph graph = repository.Resolve();
	const GraphEdge* edge = FindEdge(graph, EdgeType::kCalls, repository.Id("multiaxis.cpp", "MultiAxis::MultiAxis"),
		repository.Id("multiaxis.cpp", "MultiAxis::CyclicUpdateThread"));
	ASSERT_NE(edge, nullptr);
	EXPECT_EQ(edge->resolution, "hands_over");
}

TEST(RedSquirrelResolver, AForwardDeclarationDoesNotHideTheClassBehindAVariable)
{
	// "class Registry;" in another header and the class itself are one class: a call through a variable of that
	// type in a function of an anonymous namespace (no class around it) still resolves.
	Repository repository;
	repository.Add("core/registry.h", "namespace app { class Registry { public: int List() const; }; }\n");
	repository.Add("core/registry.cpp", "namespace app { int Registry::List() const { return 0; } }\n");
	repository.Add("core/search.h", "namespace app { class Registry; struct Search { int Count(const Registry& registry); }; }\n");
	repository.Add("tools/main.cpp",
		"#include \"core/registry.h\"\n"
		"using namespace app;\n"
		"namespace\n"
		"{\n"
		"    int PrintHelp(const Registry& registry)\n"
		"    {\n"
		"        return registry.List();\n"
		"    }\n"
		"}\n");
	const ResolvedGraph graph = repository.Resolve();
	const GraphEdge* call = FindEdge(graph, EdgeType::kCalls, repository.Id("tools/main.cpp", "(anonymous)::PrintHelp"),
		repository.Id("core/registry.cpp", "app::Registry::List"));
	ASSERT_NE(call, nullptr);
	EXPECT_EQ(call->resolution, "receiver_type");
}

// A bare call to a name defined in hundreds of unrelated files stays unresolved: any three of them would be a guess,
// and ranking them all at every call made linking a large code base take many minutes.
TEST(Resolver, BareCallToAVeryCommonNameStaysUnresolved)
{
	Repository repository;
	for (int index = 0; index < 70; ++index)
		repository.Add("mod" + std::to_string(index) + "/part.cpp", "void Update() {}\n");
	repository.Add("app/main.cpp", "void Run() { Update(); }\n");
	const ResolvedGraph many = repository.Resolve();
	const std::string run = repository.Id("app/main.cpp", "Run");
	EXPECT_EQ(std::count_if(many.edges.begin(), many.edges.end(), [&](const GraphEdge& edge) { return edge.type == "calls" && edge.sourceId == run; }), 0);
}
