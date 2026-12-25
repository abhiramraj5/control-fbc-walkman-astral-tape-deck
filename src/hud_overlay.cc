#include "hud_overlay.hh"
#include "log.hh"
#include "MinHook.h"

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_dx12.h"
#include "imgui_impl_win32.h"

#include <Windows.h>
#include <Xinput.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace cw::hud
{
	namespace
	{
		WalkmanController* gCtrl = nullptr;
		WwiseBridge* gWwise = nullptr;
		bool gIsDx11 = false;
		HWND gGameHwnd = nullptr;
		WNDPROC gOrigWndProc = nullptr;
		std::atomic<bool> gReady{ false };
		std::atomic<bool> gTerminating{ false };
		bool gImGuiInit = false;
		bool gLastMutedSent = false;
		std::atomic<LONG> gRectL{ 0 }, gRectT{ 0 }, gRectR{ 0 }, gRectB{ 0 };
		std::atomic<bool> gRectValid{ false };
		std::atomic<bool> gSearchTyping{ false }; // true ONLY while Search InputText is focused (blocks game keys cleanly!)
		char gSearchBuf[128]{};
		std::string gSearchPrevLower;
		const std::vector<TrackInfo>* gLastTracksPtr = nullptr;
		size_t gLastTracksCount = 0;
		std::vector<size_t> gFilteredIndices;
		std::vector<size_t> gQueuePosByIdx;
		double gStartTimeSec = 0.0;
		uintptr_t gSelfStart = 0;
		uintptr_t gSelfEnd = 0;

		// Persistent glyph range storage for ImGui Unicode fonts (Segoe UI + Nirmala UI + dynamic library CJK/Symbol fallback)
		ImVector<ImWchar> gMainGlyphRanges;
		ImVector<ImWchar> gIndicGlyphRanges;
		ImVector<ImWchar> gCjkGlyphRanges;

		// Input/camera/weapon-fire isolation hooks (active ONLY while pointerMode == true in-game)
		using GetRawInputDataFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
		using SetCursorPosFn = BOOL(WINAPI*)(int, int);
		using GetAsyncKeyStateFn = SHORT(WINAPI*)(int);
		GetRawInputDataFn gOrigRawInput = nullptr;
		SetCursorPosFn gOrigSetCursorPos = nullptr;
		GetAsyncKeyStateFn gOrigGetAsyncKeyState = nullptr;

		// DXGI / D3D hooks
		using PresentFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
		using ResizeBuffersFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
		using ExecuteCmdListsFn = void(WINAPI*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
		PresentFn gOrigPresent = nullptr;
		ResizeBuffersFn gOrigResize = nullptr;
		ExecuteCmdListsFn gOrigExecCmdLists = nullptr;

		// DX11 state
		ID3D11Device* gD11Dev = nullptr;
		ID3D11DeviceContext* gD11Ctx = nullptr;
		ID3D11RenderTargetView* gD11Rtv = nullptr;

		// DX12 state
		struct Dx12FrameCtx
		{
			ID3D12CommandAllocator* alloc = nullptr;
			ID3D12Resource* rt = nullptr;
			D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
			UINT64 fenceVal = 0;
		};
		ID3D12Device* gD12Dev = nullptr;
		ID3D12CommandQueue* gD12Queue = nullptr;
		ID3D12DescriptorHeap* gD12RtvHeap = nullptr;
		ID3D12DescriptorHeap* gD12SrvHeap = nullptr;
		ID3D12GraphicsCommandList* gD12CmdList = nullptr;
		ID3D12Fence* gD12Fence = nullptr;
		HANDLE gD12FenceEvent = nullptr;
		UINT64 gD12FenceValue = 0;
		bool gD12SrvUsed = false;
		std::vector<Dx12FrameCtx> gD12Frames;
		bool gD12BackendInit = false;
		bool gD12FormatLogged = false;

		double NowSec()
		{
			LARGE_INTEGER freq{}, ctr{};
			QueryPerformanceFrequency(&freq);
			QueryPerformanceCounter(&ctr);
			return static_cast<double>(ctr.QuadPart) / static_cast<double>(freq.QuadPart);
		}

		// UTF-8 safe truncation so multibyte Unicode titles never split into broken '?' boxes
		std::string TruncateUtf8(const std::string& s, size_t maxChars)
		{
			size_t chars = 0, i = 0;
			const size_t n = s.size();
			while (i < n)
			{
				const unsigned char c = static_cast<unsigned char>(s[i]);
				size_t len = 1;
				if ((c & 0xE0) == 0xC0) len = 2;
				else if ((c & 0xF0) == 0xE0) len = 3;
				else if ((c & 0xF8) == 0xF0) len = 4;
				if (i + len > n) break;
				if (chars + 1 > maxChars)
				{
					// Drop trailing 3 codepoints and append "..."
					size_t cut = 0, kept = 0, target = (maxChars > 3) ? (maxChars - 3) : 0;
					while (cut < n && kept < target)
					{
						const unsigned char b = static_cast<unsigned char>(s[cut]);
						size_t bl = 1;
						if ((b & 0xE0) == 0xC0) bl = 2;
						else if ((b & 0xF0) == 0xE0) bl = 3;
						else if ((b & 0xF8) == 0xF0) bl = 4;
						if (cut + bl > n) break;
						cut += bl;
						++kept;
					}
					return s.substr(0, cut) + "...";
				}
				i += len;
				++chars;
			}
			return s;
		}

		void CaptureSelfBounds()
		{
			HMODULE hMod = nullptr;
			if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCWSTR>(&CaptureSelfBounds), &hMod) && hMod)
			{
				auto base = reinterpret_cast<uintptr_t>(hMod);
				auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
				if (dos->e_magic == IMAGE_DOS_SIGNATURE)
				{
					auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
					if (nt->Signature == IMAGE_NT_SIGNATURE)
					{
						gSelfStart = base;
						gSelfEnd = base + nt->OptionalHeader.SizeOfImage;
					}
				}
			}
		}

		bool IsMouseMsg(UINT msg)
		{
			return (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK ||
			        msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_RBUTTONDBLCLK ||
			        msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP || msg == WM_MBUTTONDBLCLK ||
			        msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP || msg == WM_XBUTTONDBLCLK ||
			        msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL);
		}

		std::string ToLowerAscii(const std::string& s)
		{
			std::string out;
			out.reserve(s.size());
			for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
			return out;
		}

		void RebuildFilteredIndices(const std::vector<TrackInfo>& tracks)
		{
			std::string q = ToLowerAscii(std::string(gSearchBuf));
			if (&tracks == gLastTracksPtr && tracks.size() == gLastTracksCount && q == gSearchPrevLower)
				return;
			gLastTracksPtr = &tracks;
			gLastTracksCount = tracks.size();
			gSearchPrevLower = std::move(q);
			gFilteredIndices.clear();
			gFilteredIndices.reserve(tracks.size());
			if (gSearchPrevLower.empty())
			{
				for (size_t i = 0; i < tracks.size(); ++i) gFilteredIndices.push_back(i);
			}
			else
			{
				for (size_t i = 0; i < tracks.size(); ++i)
				{
					const std::string tl = ToLowerAscii(tracks[i].title);
					if (tl.find(gSearchPrevLower) != std::string::npos)
						gFilteredIndices.push_back(i);
				}
			}
		}

		void LoadUnicodeFonts(ImGuiIO& io)
		{
			wchar_t winDir[MAX_PATH]{};
			if (GetWindowsDirectoryW(winDir, MAX_PATH) == 0)
			{
				io.Fonts->AddFontDefault();
				return;
			}
			char segoePath[MAX_PATH]{}, nirmalaPath[MAX_PATH]{};
			std::snprintf(segoePath, sizeof(segoePath), "%ls\\Fonts\\segoeui.ttf", winDir);
			std::snprintf(nirmalaPath, sizeof(nirmalaPath), "%ls\\Fonts\\Nirmala.ttc", winDir);

			if (GetFileAttributesA(segoePath) == INVALID_FILE_ATTRIBUTES)
			{
				io.Fonts->AddFontDefault();
				log::Warn("Segoe UI font missing; fell back to default ASCII font.");
				return;
			}

			ImFontGlyphRangesBuilder mb;
			mb.AddRanges(io.Fonts->GetGlyphRangesDefault());
			static const ImWchar kExtraRanges[] = {
				0x00A0, 0x024F, // Latin-1 Supplement & Extended-A/B
				0x2000, 0x206F, // General punctuation (smart quotes, dashes, ellipsis, bullet)
				0x2190, 0x21FF, // Arrows
				0x25A0, 0x25FF, // Geometric shapes
				0x2600, 0x26FF, // Misc symbols (music notes, stars)
				0
			};
			mb.AddRanges(kExtraRanges);
			mb.BuildRanges(&gMainGlyphRanges);

			ImFontConfig cfg;
			cfg.OversampleH = 2;
			cfg.OversampleV = 2;
			cfg.PixelSnapH = false;
			io.Fonts->AddFontFromFileTTF(segoePath, 16.0f, &cfg, gMainGlyphRanges.Data);

			bool mergedIndic = false;
			if (GetFileAttributesA(nirmalaPath) != INVALID_FILE_ATTRIBUTES)
			{
				static const ImWchar kIndicRanges[] = {
					0x0900, 0x097F, // Devanagari (Hindi/Marathi)
					0x0980, 0x09FF, // Bengali
					0x0A00, 0x0A7F, // Gurmukhi
					0x0A80, 0x0AFF, // Gujarati
					0x0B80, 0x0BFF, // Tamil
					0x0C00, 0x0C7F, // Telugu
					0x0C80, 0x0CFF, // Kannada
					0x0D00, 0x0D7F, // Malayalam
					0
				};
				ImFontGlyphRangesBuilder ib;
				ib.AddRanges(kIndicRanges);
				ib.BuildRanges(&gIndicGlyphRanges);

				ImFontConfig mcfg;
				mcfg.MergeMode = true;
				mcfg.FontNo = 0;
				mcfg.OversampleH = 2;
				mcfg.OversampleV = 1;
				mcfg.PixelSnapH = false;
				mergedIndic = (io.Fonts->AddFontFromFileTTF(nirmalaPath, 16.5f, &mcfg, gIndicGlyphRanges.Data) != nullptr);
			}
			bool mergedCjk = false;
			if (gCtrl)
			{
				// Build minimal glyph range strictly for CJK / bracket / symbol codepoints present in the scanned library!
				const auto libSnap = gCtrl->GetSnapshot();
				if (libSnap.tracks)
				{
					std::string allCjkUtf8;
					bool needCjk = false;
					for (const auto& tr : *libSnap.tracks)
					{
						const std::string& t = tr.title;
						for (size_t i = 0; i < t.size(); )
						{
							const unsigned char c0 = static_cast<unsigned char>(t[i]);
							uint32_t cp = c0;
							size_t len = 1;
							if ((c0 & 0xE0) == 0xC0 && i + 1 < t.size()) { len = 2; cp = ((c0 & 0x1Fu) << 6) | (t[i + 1] & 0x3Fu); }
							else if ((c0 & 0xF0) == 0xE0 && i + 2 < t.size()) { len = 3; cp = ((c0 & 0x0Fu) << 12) | ((t[i + 1] & 0x3Fu) << 6) | (t[i + 2] & 0x3Fu); }
							else if ((c0 & 0xF8) == 0xF0 && i + 3 < t.size()) { len = 4; cp = ((c0 & 0x07u) << 18) | ((t[i + 1] & 0x3Fu) << 12) | ((t[i + 2] & 0x3Fu) << 6) | (t[i + 3] & 0x3Fu); }
							if ((cp >= 0x2E80u && cp <= 0x9FFFu) || (cp >= 0xAC00u && cp <= 0xD7AFu) || (cp >= 0xFF00u && cp <= 0xFFEFu))
							{
								allCjkUtf8.append(t, i, len);
								needCjk = true;
							}
							i += len;
						}
					}
					if (needCjk)
					{
						const char* cjkCandidates[] = { "YuGothR.ttc", "msyh.ttc", "msgothic.ttc", "malgun.ttf" };
						for (const char* cf : cjkCandidates)
						{
							char cjkPath[MAX_PATH]{};
							std::snprintf(cjkPath, sizeof(cjkPath), "%ls\\Fonts\\%s", winDir, cf);
							if (GetFileAttributesA(cjkPath) != INVALID_FILE_ATTRIBUTES)
							{
								ImFontGlyphRangesBuilder cb;
								cb.AddText(allCjkUtf8.c_str());
								cb.BuildRanges(&gCjkGlyphRanges);
								ImFontConfig ccfg;
								ccfg.MergeMode = true;
								ccfg.FontNo = 0;
								ccfg.OversampleH = 1;
								ccfg.OversampleV = 1;
								mergedCjk = (io.Fonts->AddFontFromFileTTF(cjkPath, 16.0f, &ccfg, gCjkGlyphRanges.Data) != nullptr);
								if (mergedCjk) break;
							}
						}
					}
				}
			}
			log::Info("Loaded Unicode font: Segoe UI%s%s",
				mergedIndic ? " + Nirmala UI (Indic)" : "",
				mergedCjk ? " + CJK (library-only)" : "");
		}

		void Dx12SrvAlloc(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu)
		{
			(void)gD12SrvUsed;
			gD12SrvUsed = true;
			*outCpu = info->SrvDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
			*outGpu = info->SrvDescriptorHeap->GetGPUDescriptorHandleForHeapStart();
		}
		void Dx12SrvFree(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE) { gD12SrvUsed = false; }

		void Dx12WaitIdle()
		{
			if (!gD12Queue || !gD12Fence || !gD12FenceEvent) return;
			const UINT64 val = ++gD12FenceValue;
			if (SUCCEEDED(gD12Queue->Signal(gD12Fence, val)) && gD12Fence->GetCompletedValue() < val)
			{
				gD12Fence->SetEventOnCompletion(val, gD12FenceEvent);
				WaitForSingleObject(gD12FenceEvent, 2000);
			}
		}

		void Dx12ReleaseRenderTargets()
		{
			Dx12WaitIdle();
			for (auto& f : gD12Frames)
			{
				if (f.rt) { f.rt->Release(); f.rt = nullptr; }
				if (f.alloc) { f.alloc->Release(); f.alloc = nullptr; }
			}
			gD12Frames.clear();
		}

		bool Dx12EnsureFrameTargets(IDXGISwapChain* sc)
		{
			if (!gD12Dev || !gD12Queue) return false;
			if (!gD12Frames.empty()) return true;

			DXGI_SWAP_CHAIN_DESC desc{};
			if (FAILED(sc->GetDesc(&desc))) return false;
			const UINT count = std::max<UINT>(1, desc.BufferCount);

			if (!gD12RtvHeap)
			{
				D3D12_DESCRIPTOR_HEAP_DESC hd{};
				hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
				hd.NumDescriptors = count;
				hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
				if (FAILED(gD12Dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&gD12RtvHeap)))) return false;
			}
			if (!gD12SrvHeap)
			{
				D3D12_DESCRIPTOR_HEAP_DESC hd{};
				hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
				hd.NumDescriptors = 4;
				hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
				if (FAILED(gD12Dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&gD12SrvHeap)))) return false;
			}
			if (!gD12Fence)
			{
				if (FAILED(gD12Dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gD12Fence)))) return false;
				gD12FenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			}

			const SIZE_T rtvInc = gD12Dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
			D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = gD12RtvHeap->GetCPUDescriptorHandleForHeapStart();
			gD12Frames.resize(count);
			for (UINT i = 0; i < count; ++i)
			{
				if (FAILED(gD12Dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&gD12Frames[i].alloc))))
					return false;
				if (FAILED(sc->GetBuffer(i, IID_PPV_ARGS(&gD12Frames[i].rt))))
					return false;
				gD12Frames[i].rtv = rtvHandle;
				gD12Dev->CreateRenderTargetView(gD12Frames[i].rt, nullptr, rtvHandle);
				rtvHandle.ptr += rtvInc;
			}
			if (!gD12CmdList)
			{
				if (FAILED(gD12Dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, gD12Frames[0].alloc, nullptr, IID_PPV_ARGS(&gD12CmdList))))
					return false;
				gD12CmdList->Close();
			}
			if (!gD12BackendInit)
			{
				if (!gD12FormatLogged)
				{
					gD12FormatLogged = true;
					const bool isHdrFmt = (desc.BufferDesc.Format == DXGI_FORMAT_R10G10B10A2_UNORM ||
					                       desc.BufferDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
					log::Info("DX12 swapchain format=%u buffers=%u (%s)",
						static_cast<unsigned>(desc.BufferDesc.Format), count,
						isHdrFmt ? "10-bit SDR/HDR10" : "8-bit SDR/UNORM");
				}
				ImGui_ImplDX12_InitInfo init{};
				init.Device = gD12Dev;
				init.CommandQueue = gD12Queue;
				init.NumFramesInFlight = static_cast<int>(count);
				init.RTVFormat = desc.BufferDesc.Format;
				init.DSVFormat = DXGI_FORMAT_UNKNOWN;
				init.SrvDescriptorHeap = gD12SrvHeap;
				init.SrvDescriptorAllocFn = Dx12SrvAlloc;
				init.SrvDescriptorFreeFn = Dx12SrvFree;
				if (!ImGui_ImplDX12_Init(&init)) return false;
				gD12BackendInit = true;
			}
			return true;
		}

		void D11ReleaseRtv()
		{
			if (gD11Rtv) { gD11Rtv->Release(); gD11Rtv = nullptr; }
		}

		bool D11EnsureRtv(IDXGISwapChain* sc)
		{
			if (gD11Rtv) return true;
			ID3D11Texture2D* back = nullptr;
			if (FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return false;
			HRESULT hr = gD11Dev->CreateRenderTargetView(back, nullptr, &gD11Rtv);
			back->Release();
			return SUCCEEDED(hr);
		}

		bool IsCursorInsideOverlay(HWND hwnd)
		{
			if (!gRectValid.load(std::memory_order_acquire) || !hwnd) return false;
			POINT pt{};
			if (!GetCursorPos(&pt)) return false;
			if (!ScreenToClient(hwnd, &pt)) return false;
			return (pt.x >= gRectL.load(std::memory_order_relaxed) &&
			        pt.x <= gRectR.load(std::memory_order_relaxed) &&
			        pt.y >= gRectT.load(std::memory_order_relaxed) &&
			        pt.y <= gRectB.load(std::memory_order_relaxed));
		}

		UINT WINAPI HookGetRawInputData(HRAWINPUT hRaw, UINT cmd, LPVOID pData, PUINT pcbSize, UINT cbHeader)
		{
			UINT res = gOrigRawInput(hRaw, cmd, pData, pcbSize, cbHeader);
			if (gCtrl && gCtrl->IsInteractiveMenu() && IsCursorInsideOverlay(gGameHwnd) &&
				cmd == RID_INPUT && pData && res > 0 && res != static_cast<UINT>(-1))
			{
				auto* ri = reinterpret_cast<RAWINPUT*>(pData);
				if (ri->header.dwType == RIM_TYPEMOUSE)
				{
					ri->data.mouse.lLastX = 0;
					ri->data.mouse.lLastY = 0;
					ri->data.mouse.usButtonFlags = 0;
					ri->data.mouse.usButtonData = 0;
				}
			}
			return res;
		}

		BOOL WINAPI HookSetCursorPos(int x, int y)
		{
			return gOrigSetCursorPos(x, y);
		}

		// Blocks Control from reading mouse clicks while hovering inside our card,
		// AND blocks game keyboard keys strictly while typing in the click-to-focus Search box!
		SHORT WINAPI HookGetAsyncKeyState(int vKey)
		{
			const uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
			const bool isExternal = !(gSelfStart && caller >= gSelfStart && caller < gSelfEnd);
			if (isExternal && gSearchTyping.load(std::memory_order_acquire))
			{
				const bool isMouse = (vKey == VK_LBUTTON || vKey == VK_RBUTTON || vKey == VK_MBUTTON ||
				                      vKey == VK_XBUTTON1 || vKey == VK_XBUTTON2);
				if (!isMouse)
					return 0;
			}
			if (isExternal && gCtrl && gCtrl->IsInteractiveMenu() && IsCursorInsideOverlay(gGameHwnd) &&
				(vKey == VK_LBUTTON || vKey == VK_RBUTTON || vKey == VK_MBUTTON ||
				 vKey == VK_XBUTTON1 || vKey == VK_XBUTTON2))
			{
				return 0;
			}
			return gOrigGetAsyncKeyState(vKey);
		}

		LRESULT CALLBACK HookWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
		{
			if (gCtrl && gImGuiInit)
			{
				// Pass typing messages to ImGui STRICTLY when the user clicked into the Search box!
				if (gSearchTyping.load(std::memory_order_acquire) && gCtrl->IsInteractiveMenu() &&
					(msg == WM_CHAR || msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP))
				{
					ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
					return 0;
				}
				// ZERO global keyboard hooks! No 'H' on foot, no WASD/Arrows/F/ESC/Tab interference!
				if (gCtrl->IsInteractiveMenu() && IsMouseMsg(msg))
				{
					ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
					// RECT-scoped swallow: clicking Crowd Control / Deadline / Resume / Options works 100% natively!
					if (IsCursorInsideOverlay(hwnd))
						return 0;
				}
			}
			return CallWindowProcW(gOrigWndProc, hwnd, msg, wp, lp);
		}

		void DrawCassetteReels(ImDrawList* dl, ImVec2 center, float s, bool spinning, double elapsed)
		{
			const float w = 44.0f * s, h = 26.0f * s;
			const ImVec2 tl(center.x - w * 0.5f, center.y - h * 0.5f);
			const ImVec2 br(center.x + w * 0.5f, center.y + h * 0.5f);
			dl->AddRectFilled(tl, br, IM_COL32(18, 21, 28, 255), 4.0f * s);
			dl->AddRect(tl, br, IM_COL32(214, 48, 48, 220), 4.0f * s, 0, 1.2f);
			const float r = 6.2f * s;
			const float angle = spinning ? static_cast<float>(elapsed * 4.0) : 0.0f;
			for (int k = 0; k < 2; ++k)
			{
				const ImVec2 c(center.x + (k == 0 ? -11.0f : 11.0f) * s, center.y - 1.0f * s);
				dl->AddCircleFilled(c, r, IM_COL32(34, 38, 48, 255), 16);
				dl->AddCircle(c, r, IM_COL32(226, 230, 238, 190), 16, 1.0f);
				for (int sp = 0; sp < 3; ++sp)
				{
					const float a = angle + sp * 2.094395f;
					dl->AddLine(c, ImVec2(c.x + std::cos(a) * (r * 0.72f), c.y + std::sin(a) * (r * 0.72f)),
						IM_COL32(240, 242, 246, 235), 1.3f);
				}
			}
			dl->AddRectFilled(ImVec2(tl.x + 8 * s, br.y - 4 * s), ImVec2(br.x - 8 * s, br.y - 1.6f * s), IM_COL32(214, 48, 48, 200));
		}

		void DrawEqBars(ImDrawList* dl, ImVec2 origin, float s, const std::array<float, 5>& bars, bool active)
		{
			const float maxH = 18.0f * s;
			for (int i = 0; i < 5; ++i)
			{
				const float lvl = active ? std::clamp(bars[i], 0.10f, 1.0f) : 0.10f;
				const float bh = maxH * lvl;
				const float x = origin.x + i * 5.6f * s;
				dl->AddRectFilled(ImVec2(x, origin.y + maxH - bh), ImVec2(x + 3.4f * s, origin.y + maxH),
					active ? IM_COL32(230, 56, 56, 245) : IM_COL32(120, 126, 140, 130), 1.5f * s);
			}
		}

		// Sleek thin clickable progress / volume bar (replaces boxy SliderFloat/SliderInt)
		bool ThinProgressBar(const char* id, ImVec2 pos, float width, float hitH, float s, float& val01, bool enabled)
		{
			ImGui::SetCursorPos(pos);
			ImGui::InvisibleButton(id, ImVec2(width, hitH));
			const bool hovered = ImGui::IsItemHovered();
			const bool active = ImGui::IsItemActive();
			bool changed = false;

			const ImVec2 mn = ImGui::GetItemRectMin();
			const ImVec2 mx = ImGui::GetItemRectMax();
			if (enabled && (active || (hovered && ImGui::IsMouseClicked(0))))
			{
				const float f = std::clamp((ImGui::GetIO().MousePos.x - mn.x) / std::max(width, 1.0f), 0.0f, 1.0f);
				val01 = f;
				changed = true;
			}

			ImDrawList* dl = ImGui::GetWindowDrawList();
			const float cy = (mn.y + mx.y) * 0.5f;
			const float th = (hovered || active) ? (4.5f * s) : (3.2f * s);
			dl->AddRectFilled(ImVec2(mn.x, cy - th * 0.5f), ImVec2(mx.x, cy + th * 0.5f), IM_COL32(48, 52, 64, 210), th * 0.5f);
			const float fillX = mn.x + width * std::clamp(val01, 0.0f, 1.0f);
			if (fillX > mn.x + 1.0f)
				dl->AddRectFilled(ImVec2(mn.x, cy - th * 0.5f), ImVec2(fillX, cy + th * 0.5f), IM_COL32(226, 52, 52, 255), th * 0.5f);
			if (enabled && (hovered || active))
				dl->AddCircleFilled(ImVec2(fillX, cy), 5.2f * s, IM_COL32(246, 248, 252, 255), 14);
			else if (val01 > 0.0f)
				dl->AddCircleFilled(ImVec2(fillX, cy), 3.4f * s, IM_COL32(240, 242, 248, 230), 12);
			return changed;
		}

		void DrawMarqueeText(ImVec2 pos, float maxWidth, const char* text, double elapsed, bool shouldScroll, ImU32 color)
		{
			ImDrawList* dl = ImGui::GetWindowDrawList();
			const ImVec2 sz = ImGui::CalcTextSize(text);
			dl->PushClipRect(pos, ImVec2(pos.x + maxWidth, pos.y + sz.y + 4.0f), true);
			float xOff = 0.0f;
			if (shouldScroll && sz.x > maxWidth)
			{
				const float travel = sz.x - maxWidth + 10.0f;
				const double speed = 34.0;
				const double hold = 1.8;
				const double moveT = static_cast<double>(travel) / speed;
				const double cycle = hold + moveT + hold + moveT;
				double ph = std::fmod(elapsed, cycle);
				if (ph < hold) xOff = 0.0f;
				else if (ph < hold + moveT) xOff = static_cast<float>((ph - hold) * speed);
				else if (ph < hold + moveT + hold) xOff = travel;
				else xOff = static_cast<float>(travel - (ph - (hold + moveT + hold)) * speed);
			}
			dl->AddText(ImVec2(pos.x - xOff, pos.y), color, text);
			dl->PopClipRect();
		}

		const char* YieldLabel(const WalkmanSnapshot& snap, char* buf, size_t cap)
		{
			if (snap.matchPhase == MatchPhase::BlockedMaze || snap.yieldReason == YieldReason::AshtrayMazeOrProtected)
				return "YIELDED: MAZE";
			if (snap.matchPhase == MatchPhase::SelectQueue)
				return "SELECT SONGS";
			if (snap.matchPhase == MatchPhase::ArmedWaitingIntro)
				return (snap.matchSource == MatchSource::Jukebox) ? "WAITING LOAD..." : "WAITING INTRO...";
			if (snap.pausedByUser) return "PAUSED";
			if (snap.isPlaying)
			{
				if (!snap.selectedQueue.empty())
				{
					std::snprintf(buf, cap, "PLAYING %zu/%zu", snap.queueCursor + 1, snap.selectedQueue.size());
					return buf;
				}
				return "PLAYING";
			}
			return "READY";
		}

		const char* MatchSourceTag(MatchSource src)
		{
			if (src == MatchSource::Jukebox) return "JUKEBOX";
			if (src == MatchSource::Shum) return "SHUM ARCADE";
			return "MATCH MUSIC";
		}

		void FormatTime(double sec, char* out, size_t cap)
		{
			if (sec < 0.0) sec = 0.0;
			const int total = static_cast<int>(sec + 0.5);
			std::snprintf(out, cap, "%d:%02d", total / 60, total % 60);
		}

		void RenderHudUi()
		{
			if (!gCtrl) return;
			const auto snap = gCtrl->GetSnapshot();
			ImGuiIO& io = ImGui::GetIO();
			// Hide completely on Main Menu, Loading Screen, or outer free-roam (>5m)!
			if (snap.hiddenByMenu || snap.uiMode == WalkmanUiMode::Off)
			{
				gRectValid.store(false, std::memory_order_release);
				gSearchTyping.store(false, std::memory_order_release);
				io.MouseDrawCursor = false;
				return;
			}
			static const std::vector<TrackInfo> kEmptyTracks;
			const std::vector<TrackInfo>& tracks = snap.tracks ? *snap.tracks : kEmptyTracks;

			// Never draw a double cursor (Control's SHUM/Expeditions/Pause menu already shows its own cursor!).
			io.MouseDrawCursor = false;
			const float s = std::clamp(snap.config.overlayScale, 0.75f, 1.75f) * std::clamp(io.DisplaySize.y / 1080.0f, 0.72f, 2.0f);
			const double elapsed = NowSec() - gStartTimeSec;
			const uint64_t nowMs = GetTickCount64();

			ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.045f, 0.052f, 0.070f, 0.90f));
			ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.36f, 0.40f, 0.48f, 0.60f));
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.15f, 0.20f, 0.92f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.20f, 0.20f, 0.94f));
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.70f, 0.14f, 0.14f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.12f, 0.14f, 0.18f, 0.92f));
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.94f, 0.95f, 0.98f, 1.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * s);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f * s);

			ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 18.0f * s, 18.0f * s), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
			const ImGuiWindowFlags wf = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
				(snap.interactiveMenu ? 0 : ImGuiWindowFlags_NoInputs);

			if (snap.uiMode == WalkmanUiMode::PlayingMinimized)
			{
				gRectValid.store(false, std::memory_order_release);
				gSearchTyping.store(false, std::memory_order_release);
				const float pw = 336.0f * s, ph = 52.0f * s;
				ImGui::SetNextWindowSize(ImVec2(pw, ph), ImGuiCond_Always);
				if (ImGui::Begin("##cw_pill", nullptr, wf))
				{
					ImDrawList* dl = ImGui::GetWindowDrawList();
					const ImVec2 wp = ImGui::GetWindowPos();
					dl->AddRectFilled(wp, ImVec2(wp.x + pw, wp.y + 3.0f * s), IM_COL32(60, 64, 76, 175), 2.0f * s);
					const float frac = (snap.hasTrack && snap.playback.durationSec > 0.0)
						? static_cast<float>(std::clamp(snap.playback.positionSec / snap.playback.durationSec, 0.0, 1.0)) : 0.0f;
					if (frac > 0.0f)
						dl->AddRectFilled(wp, ImVec2(wp.x + pw * frac, wp.y + 3.0f * s), IM_COL32(230, 52, 52, 255), 2.0f * s);

					DrawCassetteReels(dl, ImVec2(wp.x + 28 * s, wp.y + ph * 0.5f + 1.0f * s), s * 0.74f, snap.isPlaying, elapsed);
					DrawEqBars(dl, ImVec2(wp.x + pw - 40 * s, wp.y + 17 * s), s, snap.playback.eqBars, snap.isPlaying);

					std::string title;
					if (snap.matchPhase == MatchPhase::BlockedMaze) title = "Ashtray Maze (Native Audio)";
					else if (snap.hasTrack) title = snap.playback.currentTrack.title;
					else if (!snap.selectedQueue.empty() && snap.selectedQueue[0] < tracks.size())
						title = tracks[snap.selectedQueue[0]].title;
					else title = "Queue Ready";

					DrawMarqueeText(ImVec2(wp.x + 56 * s, wp.y + 8 * s), pw - 106 * s, title.c_str(),
						elapsed, snap.isPlaying && !snap.yieldedFull, IM_COL32(244, 246, 250, 255));

					char ybuf[32]{};
					ImGui::SetCursorPos(ImVec2(56 * s, 29 * s));
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.94f, 0.36f, 0.36f, 1.0f));
					if (snap.matchPhase == MatchPhase::BlockedMaze)
						ImGui::TextUnformatted("YIELDED: MAZE");
					else
						ImGui::Text("%s  (ESC: Queue)", YieldLabel(snap, ybuf, sizeof(ybuf)));
					ImGui::PopStyleColor();
				}
				ImGui::End();
			}
			else
			{
				const float pw = 388.0f * s;
				const float ph = 492.0f * s;
				ImGui::SetNextWindowSize(ImVec2(pw, ph), ImGuiCond_Always);
				if (ImGui::Begin("##cw_player", nullptr, wf))
				{
					ImDrawList* dl = ImGui::GetWindowDrawList();
					const ImVec2 wp = ImGui::GetWindowPos();
					const ImVec2 ws = ImGui::GetWindowSize();
					gRectL.store(static_cast<LONG>(wp.x), std::memory_order_relaxed);
					gRectT.store(static_cast<LONG>(wp.y), std::memory_order_relaxed);
					gRectR.store(static_cast<LONG>(wp.x + ws.x), std::memory_order_relaxed);
					gRectB.store(static_cast<LONG>(wp.y + ws.y), std::memory_order_relaxed);
					gRectValid.store(snap.interactiveMenu, std::memory_order_release);

					// Subtle FBC top accent strip + sleek glass inner sheen
					dl->AddRectFilled(wp, ImVec2(wp.x + pw, wp.y + 3.5f * s), IM_COL32(230, 52, 52, 255), 2.0f * s);
					dl->AddRectFilled(ImVec2(wp.x + 1, wp.y + 4 * s), ImVec2(wp.x + pw - 1, wp.y + 58 * s), IM_COL32(255, 255, 255, 9));

					DrawCassetteReels(dl, ImVec2(wp.x + 34 * s, wp.y + 32 * s), s * 0.90f, snap.isPlaying, elapsed);
					DrawEqBars(dl, ImVec2(wp.x + pw - 74 * s, wp.y + 22 * s), s, snap.playback.eqBars, snap.isPlaying);

					ImGui::SetCursorPos(ImVec2(66 * s, 11 * s));
					std::string headerTitle;
					if (snap.matchPhase == MatchPhase::PlayingInMatch && snap.hasTrack)
						headerTitle = TruncateUtf8(snap.playback.currentTrack.title, 22);
					else
						headerTitle = "Select Your Songs";
					ImGui::TextUnformatted(headerTitle.c_str());

					ImGui::SetCursorPos(ImVec2(66 * s, 32 * s));
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.94f, 0.36f, 0.36f, 1.0f));
					if (snap.hasTrack && snap.matchPhase == MatchPhase::PlayingInMatch)
					{
						char tCur[16]{ "0:00" }, tTot[16]{ "0:00" }, ybuf[32]{};
						FormatTime(snap.playback.positionSec, tCur, sizeof(tCur));
						FormatTime(snap.playback.durationSec, tTot, sizeof(tTot));
						ImGui::Text("%s  %s / %s", YieldLabel(snap, ybuf, sizeof(ybuf)), tCur, tTot);
					}
					else if (snap.nearDistMeters >= 0.0f && snap.matchPhase == MatchPhase::SelectQueue)
					{
						ImGui::Text("%s  %.1fm  |  %zu songs", MatchSourceTag(snap.matchSource), snap.nearDistMeters, tracks.size());
					}
					else
					{
						ImGui::Text("%s  |  %zu songs", MatchSourceTag(snap.matchSource), tracks.size());
					}
					ImGui::PopStyleColor();

					// Clean [X] close (triggers TAKE_OFF animation!)
					ImGui::SetCursorPos(ImVec2(pw - 36 * s, 15 * s));
					ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.12f, 0.13f, 0.92f));
					if (ImGui::Button("X##cw_close", ImVec2(24 * s, 24 * s))) gCtrl->OnStopAndClose();
					ImGui::PopStyleColor();

					// Thin clickable Seek Bar
					float posFrac = (snap.hasTrack && snap.playback.durationSec > 0.0)
						? static_cast<float>(std::clamp(snap.playback.positionSec / snap.playback.durationSec, 0.0, 1.0)) : 0.0f;
					if (ThinProgressBar("##cw_seek", ImVec2(12 * s, 62 * s), pw - 24 * s, 14 * s, s, posFrac, snap.hasTrack))
						gCtrl->SeekFraction(posFrac, nowMs);

					// Transport Row (NO SHUFFLE — pure ordered queue!)
					ImGui::SetCursorPos(ImVec2(12 * s, 82 * s));
					if (ImGui::Button("|<##cw_prev", ImVec2(38 * s, 26 * s))) gCtrl->PrevTrack(nowMs);
					ImGui::SameLine(0, 6 * s);
					if (ImGui::Button(snap.isPlaying ? "||##cw_pp" : "Play##cw_pp", ImVec2(58 * s, 26 * s))) gCtrl->TogglePlayPause(nowMs);
					ImGui::SameLine(0, 6 * s);
					if (ImGui::Button(">|##cw_next", ImVec2(38 * s, 26 * s))) gCtrl->NextTrack(false, nowMs);
					ImGui::SameLine(0, 10 * s);
					const bool loopOn = (snap.config.repeat == RepeatMode::All);
					if (loopOn) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.16f, 0.16f, 0.95f));
					if (ImGui::Button(loopOn ? "Loop: ALL##cw_lp" : "Loop: OFF##cw_lp", ImVec2(92 * s, 26 * s))) gCtrl->ToggleRepeat(nowMs);
					if (loopOn) ImGui::PopStyleColor();
					ImGui::SameLine(0, 8 * s);
					if (ImGui::Button("Clear##cw_clr", ImVec2(pw - 280 * s, 26 * s))) gCtrl->ClearQueue(nowMs);

					// Recommended SFX-Safe Mix Presets (NO slider!)
					ImGui::SetCursorPos(ImVec2(12 * s, 116 * s));
					ImGui::TextUnformatted("MIX:");
					const int curVol = snap.config.volume;
					const bool isQuiet = (curVol <= 45);
					const bool isBal = (curVol > 45 && curVol <= 65);
					const bool isLoud = (curVol > 65);

					ImGui::SameLine(52 * s, 0);
					if (isQuiet) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.84f, 0.20f, 0.20f, 0.96f));
					if (ImGui::Button("Quiet##cw_vq", ImVec2(82 * s, 25 * s))) gCtrl->SetVolumePreset(kVolPresetQuiet, nowMs);
					if (isQuiet) ImGui::PopStyleColor();

					ImGui::SameLine(0, 8 * s);
					if (isBal) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.84f, 0.20f, 0.20f, 0.96f));
					if (ImGui::Button("Balanced *##cw_vb", ImVec2(120 * s, 25 * s))) gCtrl->SetVolumePreset(kVolPresetBalanced, nowMs);
					if (isBal) ImGui::PopStyleColor();

					ImGui::SameLine(0, 8 * s);
					if (isLoud) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.84f, 0.20f, 0.20f, 0.96f));
					if (ImGui::Button("Loud##cw_vl", ImVec2(82 * s, 25 * s))) gCtrl->SetVolumePreset(kVolPresetLoud, nowMs);
					if (isLoud) ImGui::PopStyleColor();

					// Ordered Queue Summary Strip + Click-to-Type Search Bar (scales effortlessly to 477+ / 5000+ songs!)
					ImGui::SetCursorPos(ImVec2(12 * s, 146 * s));
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.76f, 0.80f, 0.86f, 1.0f));
					if (snap.selectedQueue.empty())
						ImGui::TextUnformatted("Tap songs below in exact order (NO shuffle)");
					else
						ImGui::Text("ORDER QUEUE: %zu selected  (plays #1 -> #%zu)", snap.selectedQueue.size(), snap.selectedQueue.size());
					ImGui::PopStyleColor();

					ImGui::SetCursorPos(ImVec2(12 * s, 166 * s));
					ImGui::SetNextItemWidth(pw - 56 * s);
					char searchHint[48]{};
					std::snprintf(searchHint, sizeof(searchHint), "Search %zu songs...", tracks.size());
					ImGui::InputTextWithHint("##cw_search", searchHint, gSearchBuf, sizeof(gSearchBuf), ImGuiInputTextFlags_AutoSelectAll);
					const bool searchActive = snap.interactiveMenu && ImGui::IsItemActive();
					gSearchTyping.store(searchActive, std::memory_order_release);
					ImGui::SameLine(0, 4 * s);
					if (ImGui::Button("x##cw_sclr", ImVec2(28 * s, 22 * s)))
						gSearchBuf[0] = '\0';

					ImGui::SetCursorPosY(194 * s);
					ImGui::Separator();

					// O(Q) queue position map + cached filter + ImGuiListClipper (O(1) visible rows/frame!)
					RebuildFilteredIndices(tracks);
					if (gQueuePosByIdx.size() < tracks.size())
						gQueuePosByIdx.resize(tracks.size(), 0);
					std::fill(gQueuePosByIdx.begin(), gQueuePosByIdx.end(), 0);
					for (size_t qi = 0; qi < snap.selectedQueue.size(); ++qi)
					{
						const size_t gi = snap.selectedQueue[qi];
						if (gi < gQueuePosByIdx.size()) gQueuePosByIdx[gi] = qi + 1;
					}

					ImGui::BeginChild("##cw_list", ImVec2(0, 260 * s), false);
					if (tracks.empty())
					{
						ImGui::TextWrapped("No songs found.\nDrop .mp3/.flac/.wav/.ogg/.m4a into:\nplugins\\ControlWalkman\\Music\\My_Playlist\\");
					}
					else if (gFilteredIndices.empty())
					{
						ImGui::TextWrapped("No songs match '%s'. Click 'x' to clear filter.", gSearchBuf);
					}
					else
					{
						ImGuiListClipper clipper;
						clipper.Begin(static_cast<int>(gFilteredIndices.size()));
						while (clipper.Step())
						{
							for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
							{
								const size_t gi = gFilteredIndices[static_cast<size_t>(row)];
								const auto& tr = tracks[gi];
								const size_t qPos = gQueuePosByIdx[gi];
								const bool inQueue = (qPos > 0);
								const bool isCur = (gi == snap.currentGlobalIdx && snap.matchPhase == MatchPhase::PlayingInMatch);

								char badge[24]{};
								if (inQueue) std::snprintf(badge, sizeof(badge), "%zu##q%zu", qPos, gi);
								else std::snprintf(badge, sizeof(badge), "+##q%zu", gi);

								if (inQueue) ImGui::PushStyleColor(ImGuiCol_Button, isCur ? ImVec4(0.95f, 0.25f, 0.25f, 1.0f) : ImVec4(0.72f, 0.16f, 0.16f, 0.94f));
								if (ImGui::Button(badge, ImVec2(32 * s, 24 * s)))
									gCtrl->ToggleQueueTrack(gi, nowMs);
								if (inQueue) ImGui::PopStyleColor();

								ImGui::SameLine(0, 6 * s);
								char labelBuf[192]{};
								const std::string tShort = TruncateUtf8(tr.title, 34);
								std::snprintf(labelBuf, sizeof(labelBuf), "%s%s##tr%zu", isCur ? "> " : "", tShort.c_str(), gi);
								if (isCur) ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.86f, 0.20f, 0.20f, 0.55f));
								if (ImGui::Selectable(labelBuf, isCur || inQueue, 0, ImVec2(0, 24 * s)))
								{
									if (snap.matchPhase == MatchPhase::PlayingInMatch)
										gCtrl->PlayTrackImmediate(gi, nowMs);
									else
										gCtrl->ToggleQueueTrack(gi, nowMs);
								}
								if (isCur) ImGui::PopStyleColor();
							}
						}
					}
					ImGui::EndChild();

					ImGui::Separator();
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.68f, 0.72f, 0.78f, 1.0f));
					if (!snap.interactiveMenu)
						ImGui::TextUnformatted("Press F or ESC to pick songs  |  X: Close + Take Off");
					else if (snap.matchPhase == MatchPhase::PlayingInMatch)
						ImGui::TextUnformatted("Click song to play now  |  +/- edits order queue");
					else
						ImGui::TextUnformatted("Ordered 1->2->3  |  Hold F to start  |  X: Close");
					ImGui::PopStyleColor();
				}
				ImGui::End();
			}

			ImGui::PopStyleVar(3);
			ImGui::PopStyleColor(7);
		}

		void TickFrameLogic()
		{
			if (!gCtrl || gTerminating.load(std::memory_order_acquire)) return;
			const uint64_t now = GetTickCount64();
			const bool minimized = (gGameHwnd && IsIconic(gGameHwnd));
			const auto cfgSnap = gCtrl->GetSnapshot().config;
			YieldStatus y{};
			if (gWwise)
			{
				static thread_local std::vector<MatchEvent> evs;
				gWwise->DrainMatchEvents(evs);
				for (const auto& ev : evs)
					gCtrl->OnMatchEvent(ev, now);
				y = gWwise->PollYield(minimized, cfgSnap.proximityOpenMeters, cfgSnap.proximityCloseMeters);
			}
			else if (minimized)
			{
				y.shouldYieldFull = true; y.hideHud = true; y.reason = YieldReason::MainMenuOrLoading;
			}

			bool wantMute = false;
			gCtrl->Tick(now, y, wantMute);
			if (gWwise && wantMute != gLastMutedSent)
			{
				gWwise->SetGameMusicMuted(wantMute);
				gLastMutedSent = wantMute;
			}
		}

		void EnsureImGuiWin32(HWND hwnd)
		{
			if (gImGuiInit || !hwnd) return;
			gGameHwnd = hwnd;
			IMGUI_CHECKVERSION();
			ImGui::CreateContext();
			ImGuiIO& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			ImGui::StyleColorsDark();
			LoadUnicodeFonts(io);
			ImGui_ImplWin32_Init(hwnd);
			gOrigWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(HookWndProc)));
			gImGuiInit = true;
			log::Info("ImGui Win32 initialized on HWND=%p", static_cast<void*>(hwnd));
		}

		void WINAPI HookExecuteCommandLists(ID3D12CommandQueue* queue, UINT num, ID3D12CommandList* const* lists)
		{
			if (!gD12Queue && queue && queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT)
			{
				bool match = true;
				if (gD12Dev)
				{
					ID3D12Device* qDev = nullptr;
					if (SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&qDev))) && qDev)
					{
						match = (qDev == gD12Dev);
						qDev->Release();
					}
					else match = false;
				}
				if (match)
				{
					gD12Queue = queue;
					log::Info("Captured DX12 direct command queue=%p (device-verified)", static_cast<void*>(queue));
				}
			}
			gOrigExecCmdLists(queue, num, lists);
		}

		HRESULT WINAPI HookResizeBuffers(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags)
		{
			if (gIsDx11) D11ReleaseRtv();
			else Dx12ReleaseRenderTargets();
			return gOrigResize(sc, count, w, h, fmt, flags);
		}

		HRESULT WINAPI HookPresent(IDXGISwapChain* sc, UINT sync, UINT flags)
		{
			if (!gTerminating.load(std::memory_order_acquire) && sc)
			{
				DXGI_SWAP_CHAIN_DESC sd{};
				const bool gotDesc = SUCCEEDED(sc->GetDesc(&sd)) && (sd.OutputWindow != nullptr);
				if (gotDesc && !gImGuiInit)
				{
					EnsureImGuiWin32(sd.OutputWindow);
					if (!gD12FormatLogged && !gIsDx11)
					{
						gD12FormatLogged = true;
						const bool isHdrFmt = (sd.BufferDesc.Format == DXGI_FORMAT_R10G10B10A2_UNORM ||
						                       sd.BufferDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
						log::Info("DX12 swapchain format=%u buffers=%u (%s)",
							static_cast<unsigned>(sd.BufferDesc.Format), sd.BufferCount,
							isHdrFmt ? "10-bit SDR/HDR10" : "8-bit SDR/UNORM");
					}
				}
				TickFrameLogic();
				const auto snap = gCtrl ? gCtrl->GetSnapshot() : WalkmanSnapshot{};
				const bool visible = (!snap.hiddenByMenu && snap.uiMode != WalkmanUiMode::Off);
				if (gImGuiInit && !visible)
					ImGui::GetIO().MouseDrawCursor = false;

				if (visible && gotDesc)
				{
					if (gIsDx11)
					{
						if (!gD11Dev && SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&gD11Dev))))
						{
							gD11Dev->GetImmediateContext(&gD11Ctx);
							ImGui_ImplDX11_Init(gD11Dev, gD11Ctx);
						}
						if (gD11Dev && gD11Ctx && D11EnsureRtv(sc))
						{
							ImGui_ImplDX11_NewFrame();
							ImGui_ImplWin32_NewFrame();
							ImGui::NewFrame();
							RenderHudUi();
							ImGui::Render();
							gD11Ctx->OMSetRenderTargets(1, &gD11Rtv, nullptr);
							ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
						}
					}
					else
					{
						if (!gD12Dev) sc->GetDevice(IID_PPV_ARGS(&gD12Dev));
						if (gD12Dev && gD12Queue && Dx12EnsureFrameTargets(sc))
						{
							IDXGISwapChain3* sc3 = nullptr;
							if (SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc3))) && sc3)
							{
								const UINT idx = sc3->GetCurrentBackBufferIndex();
								sc3->Release();
								if (idx < gD12Frames.size())
								{
									auto& fr = gD12Frames[idx];
									ImGui_ImplDX12_NewFrame();
									ImGui_ImplWin32_NewFrame();
									ImGui::NewFrame();
									RenderHudUi();
									ImGui::Render();

									if (gD12Fence && gD12FenceEvent && fr.fenceVal > 0 && gD12Fence->GetCompletedValue() < fr.fenceVal)
									{
										gD12Fence->SetEventOnCompletion(fr.fenceVal, gD12FenceEvent);
										WaitForSingleObject(gD12FenceEvent, 200);
									}
									fr.alloc->Reset();
									gD12CmdList->Reset(fr.alloc, nullptr);
									D3D12_RESOURCE_BARRIER b{};
									b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
									b.Transition.pResource = fr.rt;
									b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
									b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
									b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
									gD12CmdList->ResourceBarrier(1, &b);
									gD12CmdList->OMSetRenderTargets(1, &fr.rtv, FALSE, nullptr);
									gD12CmdList->SetDescriptorHeaps(1, &gD12SrvHeap);
									ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), gD12CmdList);
									b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
									b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
									gD12CmdList->ResourceBarrier(1, &b);
									gD12CmdList->Close();
									ID3D12CommandList* cmdLists[] = { gD12CmdList };
									gOrigExecCmdLists(gD12Queue, 1, cmdLists);
									if (gD12Fence)
									{
										fr.fenceVal = ++gD12FenceValue;
										gD12Queue->Signal(gD12Fence, fr.fenceVal);
									}
								}
							}
						}
					}
				}
			}
			return gOrigPresent(sc, sync, flags);
		}

		bool HookDx11Vtables()
		{
			WNDCLASSEXW wc{ sizeof(wc), CS_CLASSDC, DefWindowProcW, 0, 0, GetModuleHandleW(nullptr), nullptr, nullptr, nullptr, nullptr, L"CW_TMP_D11", nullptr };
			RegisterClassExW(&wc);
			HWND hw = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
			DXGI_SWAP_CHAIN_DESC sd{};
			sd.BufferCount = 1; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow = hw;
			sd.SampleDesc.Count = 1; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
			IDXGISwapChain* sc = nullptr; ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr;
			D3D_FEATURE_LEVEL fl{};
			HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
			bool ok = false;
			if (SUCCEEDED(hr) && sc)
			{
				void** vt = *reinterpret_cast<void***>(sc);
				ok = (MH_CreateHook(vt[8], reinterpret_cast<void*>(&HookPresent), reinterpret_cast<void**>(&gOrigPresent)) == MH_OK) &&
				     (MH_CreateHook(vt[13], reinterpret_cast<void*>(&HookResizeBuffers), reinterpret_cast<void**>(&gOrigResize)) == MH_OK);
				if (ok) { MH_EnableHook(vt[8]); MH_EnableHook(vt[13]); }
				sc->Release(); ctx->Release(); dev->Release();
			}
			DestroyWindow(hw); UnregisterClassW(wc.lpszClassName, wc.hInstance);
			return ok;
		}

		bool HookDx12Vtables()
		{
			WNDCLASSEXW wc{ sizeof(wc), CS_CLASSDC, DefWindowProcW, 0, 0, GetModuleHandleW(nullptr), nullptr, nullptr, nullptr, nullptr, L"CW_TMP_D12", nullptr };
			RegisterClassExW(&wc);
			HWND hw = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
			IDXGIFactory4* fac = nullptr; ID3D12Device* dev = nullptr; ID3D12CommandQueue* q = nullptr; IDXGISwapChain1* sc1 = nullptr;
			bool ok = false;
			if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fac))) &&
				SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev))))
			{
				D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
				if (SUCCEEDED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&q))))
				{
					DXGI_SWAP_CHAIN_DESC1 sd{};
					sd.Width = 64; sd.Height = 64; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
					sd.BufferCount = 2; sd.SampleDesc.Count = 1;
					sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
					if (SUCCEEDED(fac->CreateSwapChainForHwnd(q, hw, &sd, nullptr, nullptr, &sc1)))
					{
						void** qvt = *reinterpret_cast<void***>(q);
						void** svt = *reinterpret_cast<void***>(sc1);
						ok = (MH_CreateHook(qvt[10], reinterpret_cast<void*>(&HookExecuteCommandLists), reinterpret_cast<void**>(&gOrigExecCmdLists)) == MH_OK) &&
						     (MH_CreateHook(svt[8], reinterpret_cast<void*>(&HookPresent), reinterpret_cast<void**>(&gOrigPresent)) == MH_OK) &&
						     (MH_CreateHook(svt[13], reinterpret_cast<void*>(&HookResizeBuffers), reinterpret_cast<void**>(&gOrigResize)) == MH_OK);
						if (ok) { MH_EnableHook(qvt[10]); MH_EnableHook(svt[8]); MH_EnableHook(svt[13]); }
						sc1->Release();
					}
					q->Release();
				}
				dev->Release();
			}
			if (fac) fac->Release();
			DestroyWindow(hw); UnregisterClassW(wc.lpszClassName, wc.hInstance);
			return ok;
		}
	}

	bool Init(bool isDx11, WalkmanController* ctrl, WwiseBridge* wwise)
	{
		gIsDx11 = isDx11;
		gCtrl = ctrl;
		gWwise = wwise;
		gStartTimeSec = NowSec();
		CaptureSelfBounds();

		HMODULE u32 = GetModuleHandleW(L"user32.dll");
		if (u32)
		{
			void* rawFn = reinterpret_cast<void*>(GetProcAddress(u32, "GetRawInputData"));
			void* curFn = reinterpret_cast<void*>(GetProcAddress(u32, "SetCursorPos"));
			void* asyncFn = reinterpret_cast<void*>(GetProcAddress(u32, "GetAsyncKeyState"));
			if (rawFn && MH_CreateHook(rawFn, reinterpret_cast<void*>(&HookGetRawInputData), reinterpret_cast<void**>(&gOrigRawInput)) == MH_OK)
				MH_EnableHook(rawFn);
			if (curFn && MH_CreateHook(curFn, reinterpret_cast<void*>(&HookSetCursorPos), reinterpret_cast<void**>(&gOrigSetCursorPos)) == MH_OK)
				MH_EnableHook(curFn);
			if (asyncFn && MH_CreateHook(asyncFn, reinterpret_cast<void*>(&HookGetAsyncKeyState), reinterpret_cast<void**>(&gOrigGetAsyncKeyState)) == MH_OK)
				MH_EnableHook(asyncFn);
		}

		const wchar_t* waitMod = isDx11 ? L"d3d11.dll" : L"d3d12.dll";
		for (int i = 0; i < 60 && !GetModuleHandleW(waitMod); ++i) Sleep(250);

		const bool ok = isDx11 ? HookDx11Vtables() : HookDx12Vtables();
		gReady.store(ok, std::memory_order_release);
		log::Info("HUD overlay hook (%s, click-isolated): %s", isDx11 ? "DX11" : "DX12", ok ? "READY" : "FAILED");
		return ok;
	}

	void Shutdown(bool processTerminating)
	{
		gTerminating.store(true, std::memory_order_release);
		if (processTerminating) return;
		if (gGameHwnd && gOrigWndProc)
		{
			SetWindowLongPtrW(gGameHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(gOrigWndProc));
			gOrigWndProc = nullptr;
		}
		if (gImGuiInit)
		{
			if (gIsDx11) ImGui_ImplDX11_Shutdown();
			else if (gD12BackendInit) ImGui_ImplDX12_Shutdown();
			ImGui_ImplWin32_Shutdown();
			ImGui::DestroyContext();
			gImGuiInit = false;
		}
		D11ReleaseRtv();
		if (gD11Ctx) { gD11Ctx->Release(); gD11Ctx = nullptr; }
		if (gD11Dev) { gD11Dev->Release(); gD11Dev = nullptr; }
		Dx12ReleaseRenderTargets();
		if (gD12CmdList) { gD12CmdList->Release(); gD12CmdList = nullptr; }
		if (gD12SrvHeap) { gD12SrvHeap->Release(); gD12SrvHeap = nullptr; }
		if (gD12RtvHeap) { gD12RtvHeap->Release(); gD12RtvHeap = nullptr; }
		if (gD12FenceEvent) { CloseHandle(gD12FenceEvent); gD12FenceEvent = nullptr; }
		if (gD12Fence) { gD12Fence->Release(); gD12Fence = nullptr; }
		if (gD12Dev) { gD12Dev->Release(); gD12Dev = nullptr; }
	}
}
