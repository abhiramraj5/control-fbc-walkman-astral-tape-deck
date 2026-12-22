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
#include <cmath>
#include <cstdio>
#include <cstring>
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
		bool gPrevCombo = false;
		double gStartTimeSec = 0.0;

		// Input/camera lock hooks (used ONLY while pointerMode == true)
		using GetRawInputDataFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
		using SetCursorPosFn = BOOL(WINAPI*)(int, int);
		GetRawInputDataFn gOrigRawInput = nullptr;
		SetCursorPosFn gOrigSetCursorPos = nullptr;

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

		UINT WINAPI HookGetRawInputData(HRAWINPUT hRaw, UINT cmd, LPVOID pData, PUINT pcbSize, UINT cbHeader)
		{
			UINT res = gOrigRawInput(hRaw, cmd, pData, pcbSize, cbHeader);
			if (gCtrl && gCtrl->IsPointerMode() && cmd == RID_INPUT && pData && res > 0 && res != static_cast<UINT>(-1))
			{
				auto* ri = reinterpret_cast<RAWINPUT*>(pData);
				if (ri->header.dwType == RIM_TYPEMOUSE)
				{
					ri->data.mouse.lLastX = 0;
					ri->data.mouse.lLastY = 0;
					ri->data.mouse.usButtonFlags = 0;
				}
			}
			return res;
		}

		BOOL WINAPI HookSetCursorPos(int x, int y)
		{
			if (gCtrl && gCtrl->IsPointerMode()) return TRUE;
			return gOrigSetCursorPos(x, y);
		}

		LRESULT CALLBACK HookWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
		{
			if (gCtrl && gImGuiInit)
			{
				const auto snap = gCtrl->GetSnapshot();
				const bool pickerOpen = (snap.uiMode == WalkmanUiMode::PickerOpen);
				if (snap.pointerMode)
					ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);

				if (msg == WM_KEYDOWN && !(lp & (1 << 30)))
				{
					const uint64_t now = GetTickCount64();
					const int vk = static_cast<int>(wp);
					if (vk == snap.config.toggleKeyVk)
					{
						if (GetKeyState(VK_SHIFT) & 0x8000) gCtrl->OnStopAndClose();
						else gCtrl->OnToggleHotkey(now);
						return 0;
					}
					if (pickerOpen)
					{
						// ZERO character-movement or combat keys intercepted:
						// Arrow keys, WASD, Space, R (Reload), C (Crouch), F (Interact), and F1-F12 remain 100% native to Control!
						if (vk == snap.config.stopKeyVk) { gCtrl->OnStopAndClose(); return 0; }
						if (vk == 'U') { gCtrl->RescanLibrary(); return 0; }
						if (vk == VK_TAB) { gCtrl->CyclePlaylist(+1); return 0; }
						if (vk == 'L') { gCtrl->ToggleLikeSelected(now); return 0; }
						if (vk == 'M') { gCtrl->SetPointerMode(!snap.pointerMode); return 0; }
						if (vk == 'N' || vk == VK_NEXT) { gCtrl->NextTrack(false, now); return 0; }
						if (vk == 'P' || vk == VK_PRIOR) { gCtrl->PrevTrack(now); return 0; }
						if (vk == VK_OEM_PLUS || vk == VK_ADD) { gCtrl->AdjustVolume(+5, now); return 0; }
						if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) { gCtrl->AdjustVolume(-5, now); return 0; }
						if (vk == VK_BACK) { gCtrl->OnToggleMinimize(now); return 0; }
					}
				}
				if (pickerOpen && (msg == WM_KEYUP || msg == WM_CHAR))
				{
					const int vk = static_cast<int>(wp);
					if (vk == snap.config.toggleKeyVk || vk == snap.config.stopKeyVk || vk == VK_TAB)
						return 0;
				}
			}
			return CallWindowProcW(gOrigWndProc, hwnd, msg, wp, lp);
		}

		void PollGamepadCombo()
		{
			if (!gCtrl) return;
			const auto snap = gCtrl->GetSnapshot();
			if (!snap.config.gamepadCombo) return;
			XINPUT_STATE st{};
			if (XInputGetState(0, &st) == ERROR_SUCCESS)
			{
				const bool combo = (st.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) &&
				                   (st.Gamepad.wButtons & XINPUT_GAMEPAD_DPAD_LEFT);
				if (combo && !gPrevCombo) gCtrl->OnToggleHotkey(GetTickCount64());
				gPrevCombo = combo;
			}
		}

		void DrawCassetteReels(ImDrawList* dl, ImVec2 center, float s, bool spinning, double elapsed)
		{
			const float w = 44.0f * s, h = 26.0f * s;
			const ImVec2 tl(center.x - w * 0.5f, center.y - h * 0.5f);
			const ImVec2 br(center.x + w * 0.5f, center.y + h * 0.5f);
			dl->AddRectFilled(tl, br, IM_COL32(18, 20, 24, 255), 3.0f * s);
			dl->AddRect(tl, br, IM_COL32(214, 40, 40, 210), 3.0f * s, 0, 1.2f);
			const float r = 6.2f * s;
			const float angle = spinning ? static_cast<float>(elapsed * 3.8) : 0.0f;
			for (int k = 0; k < 2; ++k)
			{
				const ImVec2 c(center.x + (k == 0 ? -11.0f : 11.0f) * s, center.y - 1.0f * s);
				dl->AddCircleFilled(c, r, IM_COL32(36, 38, 44, 255), 16);
				dl->AddCircle(c, r, IM_COL32(220, 224, 232, 180), 16, 1.0f);
				for (int sp = 0; sp < 3; ++sp)
				{
					const float a = angle + sp * 2.094395f;
					dl->AddLine(c, ImVec2(c.x + std::cos(a) * (r * 0.72f), c.y + std::sin(a) * (r * 0.72f)),
						IM_COL32(236, 238, 242, 230), 1.3f);
				}
			}
			dl->AddRectFilled(ImVec2(tl.x + 8 * s, br.y - 4 * s), ImVec2(br.x - 8 * s, br.y - 1.5f * s), IM_COL32(214, 40, 40, 180));
		}

		void DrawEqBars(ImDrawList* dl, ImVec2 origin, float s, const std::array<float, 5>& bars, bool active)
		{
			for (int i = 0; i < 5; ++i)
			{
				const float lvl = active ? std::clamp(bars[i], 0.08f, 1.0f) : 0.08f;
				const float bh = (18.0f * lvl) * s;
				const float x = origin.x + i * 5.0f * s;
				dl->AddRectFilled(ImVec2(x, origin.y + 18.0f * s - bh), ImVec2(x + 3.0f * s, origin.y + 18.0f * s),
					active ? IM_COL32(214, 40, 40, 240) : IM_COL32(120, 126, 136, 140), 1.0f);
			}
		}

		const char* YieldLabel(const WalkmanSnapshot& snap)
		{
			if (snap.yieldedFull)
				return (snap.yieldReason == YieldReason::AshtrayMazeOrProtected) ? "YIELDED: MAZE/GAME" : "YIELDED: MENU";
			if (snap.ducked)
			{
				if (snap.yieldReason == YieldReason::DialogueOrVoice) return "DUCKED: VOICE";
				if (snap.yieldReason == YieldReason::DiegeticRadioOrProjector) return "DUCKED: RADIO/PROJ";
				if (snap.yieldReason == YieldReason::PauseMenu) return "PAUSED";
			}
			if (snap.pausedByUser) return "PAUSED";
			if (snap.isPlaying) return "PLAYING";
			return "READY";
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
			if (snap.uiMode == WalkmanUiMode::Off) return;

			ImGuiIO& io = ImGui::GetIO();
			io.MouseDrawCursor = snap.pointerMode; // Visible cursor while music player is open (locked camera)
			const float s = std::clamp(snap.config.overlayScale, 0.75f, 1.75f) * std::clamp(io.DisplaySize.y / 1080.0f, 0.72f, 2.0f);
			const double elapsed = NowSec() - gStartTimeSec;
			const uint64_t nowMs = GetTickCount64();

			ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.047f, 0.055f, 0.92f));
			ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.28f, 0.30f, 0.34f, 0.92f));
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.13f, 0.16f, 0.96f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.84f, 0.16f, 0.16f, 0.88f));
			ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0.84f, 0.16f, 0.16f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.14f, 0.15f, 0.18f, 0.95f));
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.93f, 0.94f, 0.96f, 1.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 5.0f * s);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.1f);

			// Top-right corner anchor (never overlaps combat, minimap, or objectives)
			ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 18.0f * s, 18.0f * s), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
			const ImGuiWindowFlags wf = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse |
				(snap.pointerMode ? 0 : ImGuiWindowFlags_NoInputs);

			if (snap.uiMode == WalkmanUiMode::PlayingMinimized)
			{
				const float pw = 264.0f * s, ph = 50.0f * s;
				ImGui::SetNextWindowSize(ImVec2(pw, ph), ImGuiCond_Always);
				if (ImGui::Begin("##cw_pill", nullptr, wf))
				{
					ImDrawList* dl = ImGui::GetWindowDrawList();
					const ImVec2 wp = ImGui::GetWindowPos();
					dl->AddRectFilled(wp, ImVec2(wp.x + pw, wp.y + 2.5f * s), IM_COL32(214, 40, 40, 255));
					DrawCassetteReels(dl, ImVec2(wp.x + 28 * s, wp.y + ph * 0.5f + 1.0f * s), s * 0.78f, snap.isPlaying, elapsed);
					DrawEqBars(dl, ImVec2(wp.x + pw - 38 * s, wp.y + 16 * s), s, snap.playback.eqBars, snap.isPlaying);

					ImGui::SetCursorPos(ImVec2(54 * s, 8 * s));
					std::string title = snap.hasTrack ? snap.playback.currentTrack.title : "No Track";
					if (title.size() > 22) title = title.substr(0, 21) + "..";
					ImGui::TextUnformatted(title.c_str());

					ImGui::SetCursorPos(ImVec2(54 * s, 26 * s));
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.84f, 0.16f, 0.16f, 1.0f));
					ImGui::Text("%s  [H] Open", YieldLabel(snap));
					ImGui::PopStyleColor();
				}
				ImGui::End();
			}
			else
			{
				const float pw = 336.0f * s;
				const float ph = snap.playlistExpanded ? (396.0f * s) : (136.0f * s);
				ImGui::SetNextWindowSize(ImVec2(pw, ph), ImGuiCond_Always);
				if (ImGui::Begin("##cw_player", nullptr, wf))
				{
					ImDrawList* dl = ImGui::GetWindowDrawList();
					const ImVec2 wp = ImGui::GetWindowPos();
					dl->AddRectFilled(wp, ImVec2(wp.x + pw, wp.y + 3.0f * s), IM_COL32(214, 40, 40, 255));

					// Clickable top header card (clicking opens/closes the Playlist drawer!)
					ImGui::SetCursorPos(ImVec2(8 * s, 10 * s));
					if (ImGui::InvisibleButton("##cw_hdr_click", ImVec2(pw - 68 * s, 44 * s)))
						gCtrl->TogglePlaylistExpanded(nowMs);
					DrawCassetteReels(dl, ImVec2(wp.x + 32 * s, wp.y + 32 * s), s * 0.92f, snap.isPlaying, elapsed);
					DrawEqBars(dl, ImVec2(wp.x + pw - 102 * s, wp.y + 22 * s), s, snap.playback.eqBars, snap.isPlaying);

					ImGui::SetCursorPos(ImVec2(62 * s, 11 * s));
					std::string title = snap.hasTrack ? snap.playback.currentTrack.title : "Click to open Playlist";
					if (title.size() > 21) title = title.substr(0, 20) + "..";
					ImGui::TextUnformatted(title.c_str());

					ImGui::SetCursorPos(ImVec2(62 * s, 30 * s));
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.84f, 0.16f, 0.16f, 1.0f));
					char tCur[16]{ "0:00" }, tTot[16]{ "0:00" };
					if (snap.hasTrack) { FormatTime(snap.playback.positionSec, tCur, sizeof(tCur)); FormatTime(snap.playback.durationSec, tTot, sizeof(tTot)); }
					ImGui::Text("%s  %s/%s", YieldLabel(snap), tCur, tTot);
					ImGui::PopStyleColor();

					// Minimize & Stop/Close buttons
					ImGui::SetCursorPos(ImVec2(pw - 56 * s, 12 * s));
					if (ImGui::Button("-##cw_min", ImVec2(22 * s, 22 * s))) gCtrl->OnToggleMinimize(nowMs);
					ImGui::SetCursorPos(ImVec2(pw - 30 * s, 12 * s));
					if (ImGui::Button("X##cw_close", ImVec2(22 * s, 22 * s))) gCtrl->OnStopAndClose();

					// Clickable Seek Bar
					ImGui::SetCursorPos(ImVec2(10 * s, 58 * s));
					float posFrac = (snap.hasTrack && snap.playback.durationSec > 0.0)
						? static_cast<float>(std::clamp(snap.playback.positionSec / snap.playback.durationSec, 0.0, 1.0)) : 0.0f;
					ImGui::SetNextItemWidth(pw - 20 * s);
					if (ImGui::SliderFloat("##cw_seek", &posFrac, 0.0f, 1.0f, ""))
						gCtrl->SeekFraction(posFrac, nowMs);

					// Transport Row: |<  Play/Pause  >|  SHF  RPT  Playlist
					ImGui::SetCursorPos(ImVec2(10 * s, 82 * s));
					if (ImGui::Button("|<##cw_prev", ImVec2(32 * s, 24 * s))) gCtrl->PrevTrack(nowMs);
					ImGui::SameLine(0, 4 * s);
					if (ImGui::Button(snap.isPlaying ? "||##cw_pp" : "Play##cw_pp", ImVec2(44 * s, 24 * s))) gCtrl->TogglePlayPause(nowMs);
					ImGui::SameLine(0, 4 * s);
					if (ImGui::Button(">|##cw_next", ImVec2(32 * s, 24 * s))) gCtrl->NextTrack(false, nowMs);
					ImGui::SameLine(0, 6 * s);
					if (snap.config.shuffle) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.12f, 0.12f, 0.95f));
					if (ImGui::Button("SHF##cw_shf", ImVec2(38 * s, 24 * s))) gCtrl->ToggleShuffle(nowMs);
					if (snap.config.shuffle) ImGui::PopStyleColor();
					ImGui::SameLine(0, 4 * s);
					const char* rptLbl = (snap.config.repeat == RepeatMode::All) ? "ALL" : (snap.config.repeat == RepeatMode::One ? "1x" : "OFF");
					if (ImGui::Button(rptLbl, ImVec2(36 * s, 24 * s))) gCtrl->CycleRepeat(nowMs);
					ImGui::SameLine(0, 6 * s);
					if (snap.playlistExpanded) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.84f, 0.16f, 0.16f, 0.95f));
					if (ImGui::Button(snap.playlistExpanded ? "Hide##cw_pl" : "List##cw_pl", ImVec2(pw - 224 * s, 24 * s)))
						gCtrl->TogglePlaylistExpanded(nowMs);
					if (snap.playlistExpanded) ImGui::PopStyleColor();

					// Compact Volume Slider Row
					ImGui::SetCursorPos(ImVec2(10 * s, 111 * s));
					ImGui::Text("VOL %3d%%", snap.config.volume);
					ImGui::SameLine(0, 6 * s);
					int vol = snap.config.volume;
					ImGui::SetNextItemWidth(pw - 92 * s);
					if (ImGui::SliderInt("##cw_vol", &vol, 0, 100, ""))
						gCtrl->SetVolumePct(vol, nowMs);

					// Expandable Playlist Drawer (only visible after clicking header / List button)
					if (snap.playlistExpanded)
					{
						ImGui::SetCursorPosY(138 * s);
						ImGui::Separator();
						// Playlist tabs + Rescan
						for (size_t pi = 0; pi < snap.playlists.size(); ++pi)
						{
							if (pi > 0) ImGui::SameLine(0, 4 * s);
							const bool activeTab = (snap.playlists[pi] == snap.activePlaylist);
							if (activeTab) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.84f, 0.16f, 0.16f, 0.95f));
							std::string tab = snap.playlists[pi];
							if (tab.size() > 11) tab = tab.substr(0, 10) + ".";
							if (ImGui::SmallButton((tab + "##tab" + std::to_string(pi)).c_str()))
								gCtrl->SetPlaylistByName(snap.playlists[pi], nowMs);
							if (activeTab) ImGui::PopStyleColor();
						}
						ImGui::SameLine();
						if (ImGui::SmallButton("Rescan##cw_u")) gCtrl->RescanLibrary();

						ImGui::Separator();
						ImGui::BeginChild("##cw_list", ImVec2(0, 202 * s), false);
						if (snap.activeIndices.empty())
						{
							ImGui::TextWrapped("No songs found.\nDrop .mp3/.flac/.wav/.ogg/.m4a into:\nplugins\\ControlWalkman\\Music\\My_Playlist\\");
						}
						else
						{
							for (size_t row = 0; row < snap.activeIndices.size(); ++row)
							{
								const size_t gi = snap.activeIndices[row];
								const auto& tr = snap.tracks[gi];
								const bool isCur = (gi == snap.currentGlobalIdx);
								const bool isLiked = (snap.likedRelPaths.count(tr.relPathUtf8) > 0);
								if (ImGui::SmallButton((std::string(isLiked ? "*" : "+") + "##lk" + std::to_string(gi)).c_str()))
									gCtrl->ToggleLikeGlobal(gi, nowMs);
								ImGui::SameLine(0, 4 * s);
								std::string label = std::string(isCur ? "> " : "") + tr.title;
								if (label.size() > 34) label = label.substr(0, 33) + "..";
								if (isCur) ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.84f, 0.16f, 0.16f, 0.55f));
								if (ImGui::Selectable((label + "##tr" + std::to_string(gi)).c_str(), isCur))
									gCtrl->PlayGlobalTrack(gi, nowMs);
								if (isCur) ImGui::PopStyleColor();
							}
						}
						ImGui::EndChild();

						ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.65f, 0.68f, 0.72f, 1.0f));
						ImGui::TextUnformatted("H: Min | Shift+H / X: Off | Arrows/WASD: Game");
						ImGui::PopStyleColor();
					}
				}
				ImGui::End();
			}

			ImGui::PopStyleVar(2);
			ImGui::PopStyleColor(7);
		}

		void TickFrameLogic()
		{
			if (!gCtrl || gTerminating.load(std::memory_order_acquire)) return;
			PollGamepadCombo();
			const bool minimized = (gGameHwnd && IsIconic(gGameHwnd));
			YieldStatus y{};
			if (gWwise) y = gWwise->PollYield(minimized);
			else if (minimized) { y.shouldDuck = true; y.reason = YieldReason::PauseMenu; }

			bool wantMute = false;
			gCtrl->Tick(GetTickCount64(), y, wantMute);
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
				// Always attach WndProc + log swapchain format on the FIRST Present() (even while hidden),
				// so the keyboard 'H' and 'Shift+H' hotkeys work immediately on launch!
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
				const bool visible = (gCtrl && gCtrl->GetUiMode() != WalkmanUiMode::Off);
				if (visible && gotDesc)
				{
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

										// Per-backbuffer fence guard prevents resetting a command allocator still in flight on the GPU.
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

		// Hook RawInput / SetCursorPos for optional pointer mode camera lock
		HMODULE u32 = GetModuleHandleW(L"user32.dll");
		if (u32)
		{
			void* rawFn = reinterpret_cast<void*>(GetProcAddress(u32, "GetRawInputData"));
			void* curFn = reinterpret_cast<void*>(GetProcAddress(u32, "SetCursorPos"));
			if (rawFn && MH_CreateHook(rawFn, reinterpret_cast<void*>(&HookGetRawInputData), reinterpret_cast<void**>(&gOrigRawInput)) == MH_OK)
				MH_EnableHook(rawFn);
			if (curFn && MH_CreateHook(curFn, reinterpret_cast<void*>(&HookSetCursorPos), reinterpret_cast<void**>(&gOrigSetCursorPos)) == MH_OK)
				MH_EnableHook(curFn);
		}

		// Wait briefly for game's graphics module before creating dummy swapchain
		const wchar_t* waitMod = isDx11 ? L"d3d11.dll" : L"d3d12.dll";
		for (int i = 0; i < 60 && !GetModuleHandleW(waitMod); ++i) Sleep(250);

		const bool ok = isDx11 ? HookDx11Vtables() : HookDx12Vtables();
		gReady.store(ok, std::memory_order_release);
		log::Info("HUD overlay hook (%s): %s", isDx11 ? "DX11" : "DX12", ok ? "READY" : "FAILED");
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
