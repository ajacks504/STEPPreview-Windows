#pragma once

#include <windows.h>
#include <string>
#include "PreviewMesh.h"

HRESULT RenderInWorker(HMODULE module, const std::string& input, unsigned side, void* pixels);
HRESULT MeshInWorker(HMODULE module, const std::string& input, HANDLE cancel, preview::Mesh& mesh);
