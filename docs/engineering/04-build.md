# Build and package

## Python

Use Python 3.12 and an approved prebuilt `llama-cpp-python==0.3.21` wheel.
Install development dependencies from an internal mirror or wheelhouse.

```powershell
python -m pip install -e ".[dev,gui-build]" `
  --extra-index-url https://abetlen.github.io/llama-cpp-python/whl/cpu
```

## GUI

Dear ImGui and nlohmann JSON remain local build inputs. pybind11 supplies the
embedding headers and CMake target.

```powershell
cmake -S ui\imgui -B ui\imgui\build `
  -DIMGUI_DIR=C:\src\imgui `
  -DNLOHMANN_INCLUDE_DIR=C:\src\third_party `
  -Dpybind11_DIR="$(python -m pybind11 --cmakedir)"
cmake --build ui\imgui\build --config Release
```

## Portable Windows folder

Collect the Python embeddable ZIP, approved llama wheel, complete offline
wheelhouse, GGUF, and built executable, then run:

```powershell
.\scripts\package_windows.ps1 `
  -PythonEmbedZip C:\packages\python-3.12.10-embed-amd64.zip `
  -LlamaWheel C:\packages\llama_cpp_python-0.3.21-py3-none-win_amd64.whl `
  -Wheelhouse C:\packages\wheelhouse `
  -ModelPath D:\models\approved.gguf `
  -GuiExe ui\imgui\build\Release\RedSquirrelApp.exe `
  -PythonExe C:\Python312\python.exe
```

The script performs no download. It writes an allowlisted model hash into the
bundle's `.env` and configures `python312._pth` for bundled `site-packages`.
