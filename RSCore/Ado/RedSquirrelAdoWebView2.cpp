#include "RedSquirrelAdoWebView2.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <utility>

#include "RedSquirrelActionLog.h"

namespace redsquirrel::ado
{
	namespace
	{
		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::string Host(const std::string& uri)
		{
			const std::string prefix = "https://";
			if (Lower(uri).rfind(prefix, 0) != 0)
				return {};
			const std::size_t end = uri.find_first_of("/?#:", prefix.size());
			return Lower(uri.substr(prefix.size(), end == std::string::npos ? std::string::npos : end - prefix.size()));
		}

		bool HostIs(const std::string& host, const std::string& domain)
		{
			return (host == domain || (host.size() > domain.size() && host.compare(host.size() - domain.size() - 1, std::string::npos, "." + domain) == 0));
		}
	}

	// Where the browser may go: the organisation and Microsoft's sign-in. Everything else is cancelled.
	bool AllowedNavigation(const std::string& uri)
	{
		if (uri == "about:blank")
			return true;
		const std::string host = Host(uri);
		return (host == "dev.azure.com" || HostIs(host, "vssps.visualstudio.com") || HostIs(host, "login.microsoftonline.com") ||
		        HostIs(host, "login.microsoft.com") || HostIs(host, "login.live.com") || HostIs(host, "microsoftazuread-sso.com"));
	}

	// The reason given for a read that did not answer 200: a 3xx means the sign-in redirected the read, so signed out.
	std::string ReasonForStatus(int status)
	{
		return (status >= 300 && status < 400 ? "signed out: sign in to Azure DevOps from the Merge view" : "");
	}

	std::string AdoLogTarget(const std::string& address)
	{
		std::string target = address;
		const std::size_t scheme = target.find("://");
		if (scheme != std::string::npos)
			target.erase(0, scheme + 3);
		const std::size_t query = target.find_first_of("?#");
		if (query != std::string::npos)
			target.erase(query);
		return target;
	}

	void RecordFetchAction(const std::string& url, const FetchReply& reply, std::chrono::steady_clock::time_point started)
	{
		std::string result;
		if (reply.error.empty())
			result = "HTTP " + std::to_string(reply.status);
		else
			result = (reply.status > 0 ? ("HTTP " + std::to_string(reply.status) + ": ") : std::string()) + reply.error.substr(0, 160);
		ActionRecordAt(ActionKind::Ado, AdoLogTarget(url), result, started);
	}

	void RecordNavigationAction(const std::string& uri, bool allowed)
	{
		ActionEntry entry;
		entry.kind = ActionKind::Outbound;
		entry.target = AdoLogTarget(uri);
		entry.result = (allowed ? "allowed" : "refused");
		entry.note = "browser navigation";
		ActionRecord(std::move(entry));
	}

	FetchReply AdoWebReader::Fetch(const std::string& url)
	{
		const std::chrono::steady_clock::time_point started = ActionClock();
		FetchReply reply = FetchUnlogged(url);
		RecordFetchAction(url, reply, started);
		return reply;
	}
}

#if defined(_WIN32) && defined(RS_HAVE_WEBVIEW2)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wrl.h>
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <deque>
#include <functional>
#include <future>
#include <thread>

#include "RedSquirrelLog.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel::ado
{
	namespace
	{
		using Microsoft::WRL::Callback;
		using Microsoft::WRL::ComPtr;
		using Microsoft::WRL::Make;

		constexpr UINT runTasks = WM_APP + 1;
		constexpr std::size_t largestReply = 16 * 1024 * 1024;
		const wchar_t* const windowClass = L"RedSquirrelAdoReader";

		std::wstring Wide(const std::string& text)
		{
			if (text.empty())
				return {};
			const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			std::wstring wide(static_cast<std::size_t>(length), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
			return wide;
		}

		std::string Narrow(const wchar_t* text)
		{
			if (text == nullptr || *text == L'\0')
				return {};
			const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
			std::string narrow(static_cast<std::size_t>(length > 0 ? length - 1 : 0), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text, -1, narrow.data(), length, nullptr, nullptr);
			return narrow;
		}

		std::string Source(ICoreWebView2* webView)
		{
			LPWSTR uri = nullptr;
			if (webView == nullptr || FAILED(webView->get_Source(&uri)))
				return {};
			const std::string source = Narrow(uri);
			CoTaskMemFree(uri);
			return source;
		}

		std::string ReadStream(IStream* stream, bool& tooLarge)
		{
			std::string body;
			tooLarge = false;
			char chunk[64 * 1024];
			ULONG read = 0;
			while (stream != nullptr && SUCCEEDED(stream->Read(chunk, sizeof(chunk), &read)) && read > 0)
			{
				body.append(chunk, read);
				if (body.size() > largestReply)
				{
					tooLarge = true;
					return {};
				}
			}
			return body;
		}
	}

	// The browser lives on its own thread with a message loop (WebView2 needs one). Callers hand it tasks; a read
	// navigates to the API address itself, so the browser sends the person's sign-in like any page, and the reply is
	// taken from WebView2's response event in C++. No script runs: scripts are on only while a person signs in.
	struct AdoWebReader::Impl
	{
		std::string organisation;
		std::filesystem::path profile;
		std::string home;     // the organisation's origin with a bare JSON page
		std::string origin;   // https://dev.azure.com/<organisation>/

		std::thread thread;
		std::atomic<DWORD> threadId{ 0 };
		HWND window = nullptr;
		ComPtr<ICoreWebView2Environment> environment;
		ComPtr<ICoreWebView2Controller> controller;
		ComPtr<ICoreWebView2> webView;

		std::mutex mutex;   // tasks, the read in flight and the start error
		std::deque<std::function<void()>> tasks;
		std::string reading;                        // the address being read; empty when none (browser thread)
		std::shared_ptr<std::promise<FetchReply>> answer;
		std::string startError;
		std::mutex oneRead;                         // one read at a time: they are navigations of one view
		std::atomic<bool> ready{ false };
		bool signingIn = false;
		bool contentPending = false;   // the reply arrived and its body is being read (browser thread)

		bool OnOrigin(const std::string& uri) const { return (Lower(uri).rfind(Lower(origin), 0) == 0); }

		void SetStartError(std::string reason)
		{
			std::lock_guard lock(mutex);
			startError = std::move(reason);
		}

		std::string StartError()
		{
			std::lock_guard lock(mutex);
			return startError;
		}

		void Post(std::function<void()> task)
		{
			{
				std::lock_guard lock(mutex);
				tasks.push_back(std::move(task));
			}
			PostThreadMessageW(threadId.load(), runTasks, 0, 0);
		}

		void RunTasks()
		{
			std::deque<std::function<void()>> now;
			{
				std::lock_guard lock(mutex);
				now.swap(tasks);
			}
			for (std::function<void()>& task : now)
				task();
		}

		// The read in flight gets its reply once; later events for it are ignored.
		void Finish(FetchReply reply)
		{
			std::shared_ptr<std::promise<FetchReply>> waiting;
			{
				std::lock_guard lock(mutex);
				waiting = std::exchange(answer, nullptr);
				reading.clear();
			}
			if (waiting)
				waiting->set_value(std::move(reply));
		}

		std::string Reading()
		{
			std::lock_guard lock(mutex);
			return reading;
		}

		void Fit()
		{
			if (controller == nullptr || window == nullptr)
				return;
			RECT bounds{};
			GetClientRect(window, &bounds);
			controller->put_Bounds(bounds);
		}

		void SetScripts(bool on)
		{
			ComPtr<ICoreWebView2Settings> settings;
			if (webView != nullptr && SUCCEEDED(webView->get_Settings(&settings)))
				settings->put_IsScriptEnabled(on ? TRUE : FALSE);
		}

		// Every setting a page could use against RedSquirrel or the person is off.
		void LockDown()
		{
			ComPtr<ICoreWebView2Settings> settings;
			if (SUCCEEDED(webView->get_Settings(&settings)))
			{
				settings->put_AreDevToolsEnabled(FALSE);
				settings->put_AreDefaultContextMenusEnabled(FALSE);
				settings->put_AreDefaultScriptDialogsEnabled(FALSE);
				settings->put_AreHostObjectsAllowed(FALSE);
				settings->put_IsStatusBarEnabled(FALSE);
				settings->put_IsZoomControlEnabled(FALSE);
				settings->put_IsScriptEnabled(FALSE);
				settings->put_IsWebMessageEnabled(FALSE);
				ComPtr<ICoreWebView2Settings3> keys;
				if (SUCCEEDED(settings.As(&keys)))
					keys->put_AreBrowserAcceleratorKeysEnabled(FALSE);
				ComPtr<ICoreWebView2Settings4> autofill;
				if (SUCCEEDED(settings.As(&autofill)))
				{
					autofill->put_IsPasswordAutosaveEnabled(FALSE);
					autofill->put_IsGeneralAutofillEnabled(FALSE);
				}
			}
			EventRegistrationToken token{};
			webView->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
				[this](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT
				{
					LPWSTR uri = nullptr;
					args->get_Uri(&uri);
					const std::string target = Narrow(uri);
					CoTaskMemFree(uri);
					ready = false;
					const bool allowedTarget = AllowedNavigation(target);
					RecordNavigationAction(target, allowedTarget);
					if (!allowedTarget)
					{
						args->put_Cancel(TRUE);
						Log(LogLevel::Warning, "ADO reader: navigation refused to " + Host(target));
					}
					return S_OK;
				}).Get(), &token);
			webView->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
				[this](ICoreWebView2* sender, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT
				{
					BOOL success = FALSE;
					args->get_IsSuccess(&success);
					const std::string source = Source(sender);
					if (!Reading().empty() && !contentPending)   // a read that ended without a usable reply (cancelled, refused, sent to sign-in)
						Finish({ 0, {}, OnOrigin(source) ? "Azure DevOps sent no reply" : "signed out: sign in to Azure DevOps from the Merge view" });
					if (!success || !OnOrigin(source))
						return S_OK;
					if (signingIn)
					{
						signingIn = false;   // signed in: scripts off again, back to the bare page, out of sight
						ShowWindow(window, SW_HIDE);
						SetScripts(false);
						webView->Navigate(Wide(home).c_str());
						return S_OK;
					}
					ready = true;
					return S_OK;
				}).Get(), &token);
			// The reply of a read: the response to the very address asked for, read in C++.
			ComPtr<ICoreWebView2_2> responses;
			if (SUCCEEDED(webView.As(&responses)))
				responses->add_WebResourceResponseReceived(Callback<ICoreWebView2WebResourceResponseReceivedEventHandler>(
					[this](ICoreWebView2*, ICoreWebView2WebResourceResponseReceivedEventArgs* args) -> HRESULT
					{
						const std::string wanted = Reading();
						ComPtr<ICoreWebView2WebResourceRequest> request;
						LPWSTR uri = nullptr;
						if (wanted.empty() || FAILED(args->get_Request(&request)) || FAILED(request->get_Uri(&uri)))
							return S_OK;
						const bool same = Narrow(uri) == wanted;
						CoTaskMemFree(uri);
						ComPtr<ICoreWebView2WebResourceResponseView> response;
						if (!same || FAILED(args->get_Response(&response)))
							return S_OK;
						int status = 0;
						response->get_StatusCode(&status);
						if (status != 200)
						{
							Finish({ status, {}, ReasonForStatus(status) });
							return S_OK;
						}
						contentPending = true;
						response->GetContent(Callback<ICoreWebView2WebResourceResponseViewGetContentCompletedHandler>(
							[this, status](HRESULT result, IStream* content) -> HRESULT
							{
								contentPending = false;
								bool tooLarge = false;
								std::string body = SUCCEEDED(result) ? ReadStream(content, tooLarge) : std::string();
								if (tooLarge)
									Finish({ 0, {}, "reply larger than 16 MB" });
								else if (content == nullptr || FAILED(result))
									Finish({ 0, {}, "the reply's content was not available" });
								else
									Finish({ status, std::move(body), {} });
								return S_OK;
							}).Get());
						return S_OK;
					}).Get(), &token);
			webView->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
				[](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT
				{
					args->put_Handled(TRUE);   // no pop-ups
					return S_OK;
				}).Get(), &token);
			webView->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>(
				[](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT
				{
					args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);   // camera, clipboard, notifications, ...
					return S_OK;
				}).Get(), &token);
			ComPtr<ICoreWebView2_4> downloads;
			if (SUCCEEDED(webView.As(&downloads)))
				downloads->add_DownloadStarting(Callback<ICoreWebView2DownloadStartingEventHandler>(
					[](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT
					{
						args->put_Cancel(TRUE);
						return S_OK;
					}).Get(), &token);
		}

		void CreateBrowser()
		{
			auto options = Make<CoreWebView2EnvironmentOptions>();
			options->put_AllowSingleSignOnUsingOSPrimaryAccount(TRUE);   // the Windows account's sign-in, conditional access included
			const HRESULT started = CreateCoreWebView2EnvironmentWithOptions(nullptr, profile.wstring().c_str(), options.Get(),
				Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
					[this](HRESULT result, ICoreWebView2Environment* created) -> HRESULT
					{
						if (FAILED(result) || created == nullptr)
						{
							SetStartError("Edge WebView2 could not start (is the WebView2 runtime installed?)");
							return S_OK;
						}
						environment = created;
						return environment->CreateCoreWebView2Controller(window, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
							[this](HRESULT made, ICoreWebView2Controller* createdController) -> HRESULT
							{
								if (FAILED(made) || createdController == nullptr)
								{
									SetStartError("Edge WebView2 could not open its view");
									return S_OK;
								}
								controller = createdController;
								controller->get_CoreWebView2(&webView);
								Fit();
								LockDown();
								webView->Navigate(Wide(home).c_str());
								return S_OK;
							}).Get());
					}).Get());
			if (FAILED(started))
				SetStartError("Edge WebView2 is not available on this PC");
		}

		static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
		{
			if (message == WM_NCCREATE)
				SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
			Impl* impl = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
			if (impl != nullptr && message == WM_SIZE)
				impl->Fit();
			if (message == WM_CLOSE)
			{
				ShowWindow(window, SW_HIDE);   // closing the sign-in window only hides it
				return 0;
			}
			return DefWindowProcW(window, message, wParam, lParam);
		}

		void Run()
		{
			CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
			MSG message{};
			PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);   // the queue exists before anyone posts
			threadId = GetCurrentThreadId();
			WNDCLASSEXW windowType{ sizeof(WNDCLASSEXW) };
			windowType.lpfnWndProc = &Impl::WindowProc;
			windowType.hInstance = GetModuleHandleW(nullptr);
			windowType.lpszClassName = windowClass;
			RegisterClassExW(&windowType);   // a second registration fails harmlessly
			window = CreateWindowExW(0, windowClass, L"RedSquirrel · sign in to Azure DevOps", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
				560, 720, nullptr, nullptr, windowType.hInstance, this);
			CreateBrowser();
			while (GetMessageW(&message, nullptr, 0, 0) > 0)
			{
				if (message.hwnd == nullptr && message.message == runTasks)
				{
					RunTasks();
					continue;
				}
				TranslateMessage(&message);
				DispatchMessageW(&message);
			}
			Finish({ 0, {}, "RedSquirrel is closing" });
			if (controller != nullptr)
				controller->Close();
			webView.Reset();
			controller.Reset();
			environment.Reset();
			if (window != nullptr)
				DestroyWindow(window);
			CoUninitialize();
		}
	};

	bool AdoWebReaderBuilt()
	{
		return true;
	}

	AdoWebReader::AdoWebReader(std::unique_ptr<Impl> implToUse) : impl(std::move(implToUse)) {}

	std::shared_ptr<AdoWebReader> AdoWebReader::Start(const std::filesystem::path& profileFolder, const std::string& organisation)
	{
		auto impl = std::make_unique<Impl>();
		impl->organisation = organisation;
		impl->profile = profileFolder;
		impl->origin = "https://dev.azure.com/" + organisation + "/";
		impl->home = impl->origin + "_apis/connectionData?api-version=7.1-preview";
		std::error_code ignored;
		std::filesystem::create_directories(profileFolder, ignored);
		Impl* raw = impl.get();
		raw->thread = std::thread([raw] { raw->Run(); });
		for (int wait = 0; wait < 200 && raw->threadId.load() == 0; ++wait)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		return std::shared_ptr<AdoWebReader>(new AdoWebReader(std::move(impl)));
	}

	AdoWebReader::~AdoWebReader()
	{
		if (impl->threadId.load() != 0)
			PostThreadMessageW(impl->threadId.load(), WM_QUIT, 0, 0);
		if (impl->thread.joinable())
			impl->thread.join();
	}

	bool AdoWebReader::SignedIn() const
	{
		return impl->ready.load();
	}

	FetchReply AdoWebReader::FetchUnlogged(const std::string& url)
	{
		AssertNotUiThread("network");
		if (!IsAllowedUrl(url, impl->organisation))
			return { 0, {}, "refused: not a read of this organisation's ADO API" };
		if (const std::string problem = impl->StartError(); !problem.empty())
			return { 0, {}, problem };
		if (!impl->ready.load())
			return { 0, {}, "signed out: sign in to Azure DevOps from the Merge view" };
		std::lock_guard one(impl->oneRead);
		auto answer = std::make_shared<std::promise<FetchReply>>();
		std::future<FetchReply> reply = answer->get_future();
		{
			std::lock_guard lock(impl->mutex);
			impl->reading = url;
			impl->answer = answer;
		}
		Impl* raw = impl.get();
		impl->Post([raw, url] {
			if (raw->webView == nullptr || FAILED(raw->webView->Navigate(Wide(url).c_str())))   // a GET with the browser's own sign-in
				raw->Finish({ 0, {}, "the browser could not open the address" });
		});
		// Waits in short slices so leaving the page or closing the window ends the read within a few milliseconds
		// (one wait of up to 30 s kept the sync thread, and so the close, waiting).
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
		while (reply.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready)
		{
			if (FetchCancelled())
			{
				impl->Finish({ 0, {}, "stopped" });
				return reply.get();
			}
			if (std::chrono::steady_clock::now() >= deadline)
			{
				impl->Finish({ 0, {}, "Azure DevOps did not answer in 30 s" });
				return reply.get();
			}
		}
		return reply.get();
	}

	void AdoWebReader::ShowSignIn()
	{
		Impl* raw = impl.get();
		impl->Post([raw] {
			if (raw->webView == nullptr)
				return;
			raw->signingIn = true;
			raw->SetScripts(true);   // Microsoft's sign-in page needs them; off again once back on dev.azure.com
			ShowWindow(raw->window, SW_SHOWNORMAL);
			SetForegroundWindow(raw->window);
			raw->Fit();
			raw->webView->Navigate(Wide(raw->origin).c_str());
		});
	}

	void AdoWebReader::SignOut()
	{
		Impl* raw = impl.get();
		impl->Post([raw] {
			raw->ready = false;
			ComPtr<ICoreWebView2_13> withProfile;
			ComPtr<ICoreWebView2Profile> profile;
			ComPtr<ICoreWebView2Profile2> clearing;
			if (raw->webView != nullptr && SUCCEEDED(raw->webView.As(&withProfile)) && SUCCEEDED(withProfile->get_Profile(&profile)) &&
			    SUCCEEDED(profile.As(&clearing)))
				clearing->ClearBrowsingDataAll(Callback<ICoreWebView2ClearBrowsingDataCompletedHandler>([](HRESULT) -> HRESULT { return S_OK; }).Get());
		});
	}
}

#else

namespace redsquirrel::ado
{
	struct AdoWebReader::Impl
	{
	};

	bool AdoWebReaderBuilt()
	{
		return false;
	}

	AdoWebReader::AdoWebReader(std::unique_ptr<Impl> implToUse) : impl(std::move(implToUse)) {}
	AdoWebReader::~AdoWebReader() = default;

	std::shared_ptr<AdoWebReader> AdoWebReader::Start(const std::filesystem::path&, const std::string&)
	{
		return nullptr;
	}

	FetchReply AdoWebReader::FetchUnlogged(const std::string&)
	{
		return { 0, {}, "the ADO reader is not built into this RedSquirrel" };
	}

	bool AdoWebReader::SignedIn() const
	{
		return false;
	}

	void AdoWebReader::ShowSignIn() {}
	void AdoWebReader::SignOut() {}
}

#endif

#include <utility>

namespace redsquirrel::ado
{
	void AdoReaderHolder::Set(std::shared_ptr<AdoWebReader> readerToUse)
	{
		std::shared_ptr<AdoWebReader> old;
		{
			std::lock_guard lock(mutex);
			old = std::exchange(reader, std::move(readerToUse));
		}
		// old goes here, outside the lock: closing the browser waits for its thread
	}

	std::shared_ptr<AdoWebReader> AdoReaderHolder::Get() const
	{
		std::lock_guard lock(mutex);
		return reader;
	}

	AdoFetch FetchThrough(std::shared_ptr<AdoReaderHolder> holder)
	{
		if (!AdoWebReaderBuilt())
			return nullptr;
		return [holder](const std::string& url)
		{
			const std::shared_ptr<AdoWebReader> reader = holder->Get();
			return reader ? reader->Fetch(url) : FetchReply{ 0, {}, "ADO sync is off" };
		};
	}
}
