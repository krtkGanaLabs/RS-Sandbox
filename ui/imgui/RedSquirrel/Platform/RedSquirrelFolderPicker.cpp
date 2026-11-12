#include "RedSquirrelFolderPicker.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>
#pragma comment(lib, "ole32.lib")

#include <filesystem>

#include "RedSquirrelPaths.h"
#endif

namespace redsquirrel
{
	namespace
	{
		bool& PickerAllowed()
		{
			static bool allowed = true;
			return allowed;
		}
	}

	void AllowFolderPicker(bool allowed)
	{
		PickerAllowed() = allowed;
	}

	namespace
	{
		bool& SetupAllowed()
		{
			static bool allowed = true;
			return allowed;
		}
	}

	void AllowStartSetup(bool allowed)
	{
		SetupAllowed() = allowed;
	}

	bool StartSetupAllowed()
	{
		return SetupAllowed();
	}

#ifdef _WIN32
	bool HasFolderPicker()
	{
		return PickerAllowed();
	}

	std::optional<std::string> PickFolder(const std::string& title)
	{
		const HRESULT started = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		const bool ownsCom = SUCCEEDED(started);   // RPC_E_CHANGED_MODE: COM is already up in another mode, use it as it is
		std::optional<std::string> chosen;
		IFileOpenDialog* dialog = nullptr;
		if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
		{
			DWORD options = 0;
			dialog->GetOptions(&options);
			dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
			const std::wstring wideTitle = std::filesystem::path(title).wstring();
			dialog->SetTitle(wideTitle.c_str());
			if (SUCCEEDED(dialog->Show(GetActiveWindow())))
			{
				IShellItem* item = nullptr;
				if (SUCCEEDED(dialog->GetResult(&item)))
				{
					PWSTR path = nullptr;
					if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr)
					{
						chosen = ToUtf8(std::filesystem::path(path));
						CoTaskMemFree(path);
					}
					item->Release();
				}
			}
			dialog->Release();
		}
		if (ownsCom)
			CoUninitialize();
		return chosen;
	}
#else
	bool HasFolderPicker()
	{
		return false;
	}

	std::optional<std::string> PickFolder(const std::string&)
	{
		return std::nullopt;
	}
#endif
}
