#include "RedSquirrelFixtureCache.h"

#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace redsquirrel::testing_support
{
	namespace
	{
		namespace fs = std::filesystem;

		unsigned long ProcessNumber()
		{
#ifdef _WIN32
			return static_cast<unsigned long>(GetCurrentProcessId());
#else
			return static_cast<unsigned long>(getpid());
#endif
		}

		// One folder per process: a rebuilt test binary never meets a template an older one made, and shards do not share one.
		struct Cache
		{
			std::mutex gate;
			fs::path root = fs::temp_directory_path() / "rs-fixture-cache" / std::to_string(ProcessNumber());
			bool prepared = false;

			~Cache()
			{
				std::error_code ignored;
				fs::remove_all(root, ignored);
			}
		};

		Cache& TheCache()
		{
			static Cache cache;
			return cache;
		}

		std::string ReadText(const fs::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		bool ReplaceAll(std::string& text, const std::string& from, const std::string& to)
		{
			if (from.empty() || from == to)
				return false;
			bool changed = false;
			for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
			{
				text.replace(at, from.size(), to);
				changed = true;
			}
			return changed;
		}

		// git writes absolute paths with forward slashes; some tools write the native form.
		void PointGitConfigsAt(const fs::path& destination, const fs::path& template_)
		{
			const std::string fromGeneric = template_.generic_string();
			const std::string toGeneric = destination.generic_string();
			const std::string fromNative = template_.string();
			const std::string toNative = destination.string();
			std::error_code error;
			for (fs::recursive_directory_iterator at(destination, fs::directory_options::skip_permission_denied, error), end; !error && at != end; at.increment(error))
			{
				if (!at->is_regular_file(error) || at->path().filename() != "config")
					continue;
				const fs::path folder = at->path().parent_path();
				const bool inGitFolder = folder.filename() == ".git" || folder.extension() == ".git";
				if (!inGitFolder)
					continue;
				std::string text = ReadText(at->path());
				const bool changed = ReplaceAll(text, fromGeneric, toGeneric) | ReplaceAll(text, fromNative, toNative);
				if (changed)
					std::ofstream(at->path(), std::ios::binary | std::ios::trunc) << text;
			}
		}
	}

	std::string FixtureKeyOf(const std::string& dependsOn)
	{
		return std::to_string(std::hash<std::string>{}(dependsOn));
	}

	fs::path FixtureCopy(const std::string& key, const std::function<void(const fs::path&)>& build, const fs::path& destination)
	{
		Cache& cache = TheCache();
		const fs::path folder = cache.root / key;
		{
			const std::lock_guard<std::mutex> lock(cache.gate);
			if (!cache.prepared)
			{
				std::error_code ignored;
				fs::remove_all(cache.root, ignored);   // a crashed run that had this process number
				cache.prepared = true;
			}
			const fs::path marker = folder / ".fixture-complete";
			std::error_code error;
			if (!fs::exists(marker, error))
			{
				fs::remove_all(folder, error);
				fs::create_directories(folder);
				build(folder);
				std::ofstream(marker) << "complete\n";
			}
		}
		fs::create_directories(destination);
		std::error_code error;
		fs::copy(folder, destination, fs::copy_options::recursive | fs::copy_options::copy_symlinks | fs::copy_options::overwrite_existing, error);
		if (error)
			throw std::runtime_error("could not copy the fixture " + key + ": " + error.message());
		fs::remove(destination / ".fixture-complete", error);
		PointGitConfigsAt(destination, folder);
		return destination;
	}

	bool FixtureFromBashScript(const fs::path& script, const fs::path& destination)
	{
		try
		{
			FixtureCopy("script-" + FixtureKeyOf(script.generic_string() + "\n" + ReadText(script)), [&script](const fs::path& template_)
				{
					const std::string command = "bash \"" + script.string() + "\" \"" + template_.string() + "\" > /dev/null 2>&1";
					if (std::system(command.c_str()) != 0)
						throw std::runtime_error("the fixture script failed: " + script.string());
				}, destination);
			return true;
		}
		catch (const std::exception&)
		{
			return false;
		}
	}
}
