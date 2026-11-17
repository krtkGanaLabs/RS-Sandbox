#include "RedSquirrelClipboard.h"

#include <chrono>
#include <cstring>
#include <cwchar>
#include <memory>
#include <mutex>
#include <utility>

#include "imgui.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace redsquirrel
{
	namespace
	{
#ifdef _WIN32
		constexpr std::chrono::milliseconds kWriteBudget(10000);   // how long one request keeps trying while another program holds the clipboard
		constexpr DWORD kRetryPauseMilliseconds = 15;

		std::mutex& SeenLock()
		{
			static std::mutex seenLock;
			return seenLock;
		}

		std::string& SeenText()
		{
			static std::string seenText;   // what the clipboard held when it was last written or read here (SeenLock)
			return seenText;
		}

		void RememberSeen(const std::string& text)
		{
			std::lock_guard<std::mutex> guard(SeenLock());
			SeenText() = text;
		}

		std::string RecallSeen()
		{
			std::lock_guard<std::mutex> guard(SeenLock());
			return SeenText();
		}

		// Windows keeps line ends as CR LF; the app uses LF. Compare and store without the CR.
		std::string WithoutCarriageReturns(const std::string& text)
		{
			std::string plain;
			plain.reserve(text.size());
			for (std::size_t index = 0; index < text.size(); ++index)
				if (!(text[index] == '\r' && index + 1 < text.size() && text[index + 1] == '\n'))
					plain.push_back(text[index]);
			return plain;
		}

		std::wstring WideWithCrLf(const std::string& utf8)
		{
			std::wstring wide;
			if (utf8.empty())
				return wide;
			const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
			if (needed <= 0)
				return wide;
			std::wstring plain(static_cast<std::size_t>(needed), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), &plain[0], needed);
			wide.reserve(plain.size() + plain.size() / 16);
			for (std::size_t index = 0; index < plain.size(); ++index)
			{
				if (plain[index] == L'\n' && (index == 0 || plain[index - 1] != L'\r'))
					wide.push_back(L'\r');
				wide.push_back(plain[index]);
			}
			return wide;
		}

		std::string Utf8FromWide(const wchar_t* wide, std::size_t length)
		{
			if (wide == nullptr || length == 0)
				return std::string();
			const int needed = WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(length), nullptr, 0, nullptr, nullptr);
			if (needed <= 0)
				return std::string();
			std::string utf8(static_cast<std::size_t>(needed), '\0');
			WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(length), &utf8[0], needed, nullptr, nullptr);
			return WithoutCarriageReturns(utf8);
		}

		// With the clipboard open by this thread. An empty clipboard (no text on it) reads as an empty string.
		std::string TextOfOpenClipboard()
		{
			if (!IsClipboardFormatAvailable(CF_UNICODETEXT))
				return std::string();
			HANDLE data = GetClipboardData(CF_UNICODETEXT);
			if (data == nullptr)
				return std::string();
			const wchar_t* locked = static_cast<const wchar_t*>(GlobalLock(data));
			if (locked == nullptr)
				return std::string();
			const std::string text = Utf8FromWide(locked, std::wcslen(locked));
			GlobalUnlock(data);
			return text;
		}

		// With the clipboard open by this thread, owned by `owner`: replaces its content by the text.
		bool PutTextOnOpenClipboard(const std::wstring& wide)
		{
			if (!EmptyClipboard())
				return false;
			HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t));
			if (memory == nullptr)
				return false;
			wchar_t* locked = static_cast<wchar_t*>(GlobalLock(memory));
			if (locked == nullptr)
			{
				GlobalFree(memory);
				return false;
			}
			std::memcpy(locked, wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
			GlobalUnlock(memory);
			if (SetClipboardData(CF_UNICODETEXT, memory) == nullptr)
			{
				GlobalFree(memory);   // the system took ownership only when SetClipboardData succeeded
				return false;
			}
			return true;
		}

		// The writer thread's own hidden window. OpenClipboard(nullptr) would make EmptyClipboard leave no owner, and then
		// SetClipboardData fails; so the thread owns a message-only window (created and destroyed on that thread).
		class WriterWindow
		{
		public:
			WriterWindow()
			{
				handle = CreateWindowExW(0, L"STATIC", L"RedSquirrelClipboardWriter", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
			}
			~WriterWindow()
			{
				if (handle != nullptr)
					DestroyWindow(handle);
			}
			WriterWindow(const WriterWindow&) = delete;
			WriterWindow& operator=(const WriterWindow&) = delete;
			HWND Handle() const { return handle; }

		private:
			HWND handle = nullptr;
		};

		// On the writer thread: write, close, open again and read back; until it matches, or the request is replaced, or the budget is spent.
		ClipboardWriteOutcome WriteVerified(const std::string& text, const ClipboardWriteQueue::StillWanted& stillWanted)
		{
			thread_local WriterWindow window;
			ClipboardWriteOutcome outcome;
			const std::wstring wide = WideWithCrLf(text);
			const std::string expected = WithoutCarriageReturns(text);
			const auto deadline = std::chrono::steady_clock::now() + kWriteBudget;
			while (stillWanted())
			{
				++outcome.attempts;
				if (OpenClipboard(window.Handle()))
				{
					const bool put = PutTextOnOpenClipboard(wide);
					CloseClipboard();
					if (put && OpenClipboard(window.Handle()))
					{
						const std::string back = TextOfOpenClipboard();
						CloseClipboard();
						if (back == expected)
						{
							RememberSeen(expected);
							outcome.verified = true;
							return outcome;
						}
						outcome.note = "read back different text";   // another program replaced it at once; try again
					}
					else if (put)
					{
						outcome.note = "could not be reopened to verify";
					}
					else
					{
						outcome.note = "the system refused the text";
					}
				}
				else
				{
					outcome.note = "stayed busy (another program holds it)";
				}
				if (std::chrono::steady_clock::now() >= deadline)
					break;
				Sleep(kRetryPauseMilliseconds);
			}
			if (!stillWanted())
				outcome.note = "replaced by a newer write";
			return outcome;
		}

		// On the UI thread: one attempt, no waiting. False when another program has the clipboard open right now.
		bool TryReadWithoutWaiting(std::string& text)
		{
			if (!OpenClipboard(nullptr))
				return false;
			text = TextOfOpenClipboard();
			CloseClipboard();
			return true;
		}

		ClipboardWriteQueue& Queue()
		{
			static ClipboardWriteQueue queue(WriteVerified, false);
			return queue;
		}

		const char* ReadForImGui(ImGuiContext*)
		{
			static std::string held;
			std::string live;
			if (TryReadWithoutWaiting(live))
			{
				RememberSeen(live);
				held = std::move(live);
			}
			else if (!Queue().NewestUnfinishedText(held))
			{
				held = RecallSeen();   // busy right now: the text seen last (what a person pasting meets is a moment old at worst)
			}
			return held.c_str();
		}

		void WriteForImGui(ImGuiContext*, const char* text)
		{
			Queue().Submit(text != nullptr ? std::string(text) : std::string());
		}
#else
		// Elsewhere the clipboard answers at once: written and read back through ImGui on the calling thread.
		ClipboardWriteOutcome WriteThroughImGui(const std::string& text, const ClipboardWriteQueue::StillWanted&)
		{
			ClipboardWriteOutcome outcome;
			outcome.attempts = 1;
			ImGui::SetClipboardText(text.c_str());
			const char* now = ImGui::GetClipboardText();
			outcome.verified = (now != nullptr && std::strcmp(now, text.c_str()) == 0);
			if (!outcome.verified)
				outcome.note = "read back different text";
			return outcome;
		}

		ClipboardWriteQueue& Queue()
		{
			static ClipboardWriteQueue queue(WriteThroughImGui, true);
			return queue;
		}
#endif
	}

	void ClipboardInstall()
	{
#ifdef _WIN32
		ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
		platform.Platform_SetClipboardTextFn = WriteForImGui;
		platform.Platform_GetClipboardTextFn = ReadForImGui;
#endif
	}

	std::uint64_t ClipboardWrite(const std::string& text)
	{
		return Queue().Submit(text);
	}

	bool ClipboardTakeResult(ClipboardWriteResult& result)
	{
		return Queue().TakeResult(result);
	}
}
