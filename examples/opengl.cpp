// OpenGL test window for the screenshot hook.
//
// Usage: opengl_<arch>.exe [--profile=compat|core|legacy] [--ver=<major>.<minor>]
//                          [--doublebuf=0] [--vsync=0] [--debug=0|1] [--forward=1]
//   --profile   context type (default: compat); legacy uses plain wglCreateContext
//   --ver       requested GL version for ARB contexts (default: 3.3)
//   --doublebuf 0 renders single-buffered with glFlush instead of SwapBuffers
//   --vsync     0 disables wglSwapIntervalEXT vsync
//   --debug     request a debug context (default: on in Debug builds)
//   --forward   request a forward-compatible context (GL 3.0+)

#include "ExampleCommon.h"

// <windows.h> (via ExampleCommon.h) must precede <GL/gl.h>
#include <GL/gl.h>
#include <cstring>
#include <cwctype>
#include <string>
#include <string_view>

// WGL_ARB_create_context / WGL_ARB_create_context_profile constants
#ifndef WGL_CONTEXT_MAJOR_VERSION_ARB
#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#endif
#ifndef WGL_CONTEXT_MINOR_VERSION_ARB
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#endif
#ifndef WGL_CONTEXT_FLAGS_ARB
#define WGL_CONTEXT_FLAGS_ARB 0x2094
#endif
#ifndef WGL_CONTEXT_PROFILE_MASK_ARB
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#endif
#ifndef WGL_CONTEXT_DEBUG_BIT_ARB
#define WGL_CONTEXT_DEBUG_BIT_ARB 0x0001
#endif
#ifndef WGL_CONTEXT_FORWARD_COMPATIBLE_BIT_ARB
#define WGL_CONTEXT_FORWARD_COMPATIBLE_BIT_ARB 0x0002
#endif
#ifndef WGL_CONTEXT_CORE_PROFILE_BIT_ARB
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001
#endif
#ifndef WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB
#define WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB 0x00000002
#endif

namespace {

	using PFNWGLCREATECONTEXTATTRIBSARBPROC = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
	using PFNWGLSWAPINTERVALEXTPROC		= BOOL(WINAPI*)(int);

	enum class Profile {
		Compatibility,
		Core,
		Legacy
	};

	struct Options {
		Profile profile	       = Profile::Compatibility;
		int	major	       = 3;
		int	minor	       = 3;
		bool	double_buffer  = true;
		bool	vsync	       = true;
#ifdef _DEBUG
		bool debug_ctx = true;
#else
		bool debug_ctx = false;
#endif
		bool forward_compat = false;
	};

	struct AppState {
		Options opts;
		HWND	hwnd  = nullptr;
		HDC	hdc   = nullptr;
		HGLRC	hglrc = nullptr;
	};

	/// @brief Value of "--name=value" up to the next space, or empty if absent
	std::wstring_view ArgValue(std::wstring_view cmd, std::wstring_view name) {
		const auto pos = cmd.find(name);
		if (pos == std::wstring_view::npos) {
			return {};
		}
		auto value = cmd.substr(pos + name.size());
		return value.substr(0, value.find(L' '));
	}

	Options ParseArgs(const wchar_t* cmd_line) {
		Options		  opts;
		std::wstring_view sv(cmd_line ? cmd_line : L"");

		if (const auto v = ArgValue(sv, L"--profile="); v == L"core") {
			opts.profile = Profile::Core;
		} else if (v == L"legacy") {
			opts.profile = Profile::Legacy;
		}

		// Accept "<digit>.<digit>"
		if (const auto v = ArgValue(sv, L"--ver=");
		    v.size() == 3 && std::iswdigit(v[0]) && v[1] == L'.' && std::iswdigit(v[2])) {
			opts.major = v[0] - L'0';
			opts.minor = v[2] - L'0';
		}

		const auto flag = [&](std::wstring_view name, bool &out) {
			if (const auto v = ArgValue(sv, name); v == L"0") {
				out = false;
			} else if (v == L"1") {
				out = true;
			}
		};
		flag(L"--doublebuf=", opts.double_buffer);
		flag(L"--vsync=", opts.vsync);
		flag(L"--debug=", opts.debug_ctx);
		flag(L"--forward=", opts.forward_compat);
		return opts;
	}

	template<typename Fn>
	Fn GetWglProc(const char* name) {
		return reinterpret_cast<Fn>(reinterpret_cast<void*>(wglGetProcAddress(name)));
	}

	/// @brief Create a context via WGL_ARB_create_context; needs a current (temporary) context
	HGLRC CreateArbContext(HDC hdc, const Options &opts) {
		const auto create = GetWglProc<PFNWGLCREATECONTEXTATTRIBSARBPROC>("wglCreateContextAttribsARB");
		if (!create) {
			return nullptr;
		}

		int attribs[16] {};
		int n	       = 0;
		attribs[n++]   = WGL_CONTEXT_MAJOR_VERSION_ARB;
		attribs[n++]   = opts.major;
		attribs[n++]   = WGL_CONTEXT_MINOR_VERSION_ARB;
		attribs[n++]   = opts.minor;

		int flags = 0;
		if (opts.debug_ctx) {
			flags |= WGL_CONTEXT_DEBUG_BIT_ARB;
		}
		if (opts.forward_compat && opts.major >= 3) {
			flags |= WGL_CONTEXT_FORWARD_COMPATIBLE_BIT_ARB;
		}
		if (flags) {
			attribs[n++] = WGL_CONTEXT_FLAGS_ARB;
			attribs[n++] = flags;
		}

		// Profiles exist only from GL 3.2
		if (opts.major > 3 || (opts.major == 3 && opts.minor >= 2)) {
			attribs[n++] = WGL_CONTEXT_PROFILE_MASK_ARB;
			attribs[n++] = opts.profile == Profile::Core ? WGL_CONTEXT_CORE_PROFILE_BIT_ARB
								     : WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB;
		}
		return create(hdc, nullptr, attribs);
	}

	void ShutdownGl(AppState &state) {
		wglMakeCurrent(nullptr, nullptr);
		if (state.hglrc) {
			wglDeleteContext(state.hglrc);
			state.hglrc = nullptr;
		}
		if (state.hdc) {
			ReleaseDC(state.hwnd, state.hdc);
			state.hdc = nullptr;
		}
	}

	bool InitGl(HWND hwnd, AppState &state) {
		state.hwnd = hwnd;
		state.hdc  = GetDC(hwnd);
		if (!state.hdc) {
			return false;
		}

		PIXELFORMATDESCRIPTOR pfd {};
		pfd.nSize	 = sizeof(pfd);
		pfd.nVersion	 = 1;
		pfd.dwFlags	 = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | (state.opts.double_buffer ? PFD_DOUBLEBUFFER : 0);
		pfd.iPixelType	 = PFD_TYPE_RGBA;
		pfd.cColorBits	 = 32;
		pfd.cDepthBits	 = 24;
		pfd.cStencilBits = 8;
		pfd.iLayerType	 = PFD_MAIN_PLANE;

		const int format = ChoosePixelFormat(state.hdc, &pfd);
		if (format == 0 || !SetPixelFormat(state.hdc, format, &pfd)) {
			return false;
		}

		// A legacy context is always needed first: it is either the final context
		// or the current context required to resolve wglCreateContextAttribsARB
		state.hglrc = wglCreateContext(state.hdc);
		if (!state.hglrc || !wglMakeCurrent(state.hdc, state.hglrc)) {
			return false;
		}

		std::wstring label = L"Legacy WGL";
		if (state.opts.profile != Profile::Legacy) {
			if (HGLRC modern = CreateArbContext(state.hdc, state.opts)) {
				wglMakeCurrent(nullptr, nullptr);
				wglDeleteContext(state.hglrc);
				state.hglrc = modern;
				if (!wglMakeCurrent(state.hdc, state.hglrc)) {
					return false;
				}
				label = L"ARB " + std::to_wstring(state.opts.major) + L"." + std::to_wstring(state.opts.minor) +
					(state.opts.profile == Profile::Core ? L" Core" : L" Compat");
			} else {
				label = L"Fallback Legacy WGL";
			}
		}

		if (const auto swap_interval = GetWglProc<PFNWGLSWAPINTERVALEXTPROC>("wglSwapIntervalEXT")) {
			swap_interval(state.opts.vsync ? 1 : 0);
		}

		const auto size = example::ClientSize(hwnd);
		glViewport(0, 0, static_cast<GLsizei>(size.width), static_cast<GLsizei>(size.height));
		glClearColor(0.0f, 0.2f, 0.4f, 1.0f);

		const auto* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
		std::wstring title  = L"OpenGL Test [" + label + L", GL " +
				     std::wstring(version ? version : "?", version ? version + std::strlen(version) : nullptr) +
				     (state.opts.double_buffer ? L", DoubleBuf" : L", SingleBuf") +
				     (state.opts.vsync ? L", VSync]" : L", NoVSync]");
		SetWindowTextW(hwnd, title.c_str());
		return true;
	}

	void ResizeGl(HWND, AppState &, UINT w, UINT h) {
		glViewport(0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h));
	}

	void RenderFrame(HWND, AppState &state) {
		glClear(GL_COLOR_BUFFER_BIT);
		if (state.opts.double_buffer) {
			SwapBuffers(state.hdc);
		} else {
			glFlush();
		}
	}

} // namespace

int WINAPI wWinMain(HINSTANCE hinstance, HINSTANCE, PWSTR cmd_line, int ncmdshow) {
	AppState state {};
	state.opts = ParseArgs(cmd_line);
	// CS_OWNDC: OpenGL needs a DC that stays valid for the window's lifetime
	return example::RunExample<AppState>(
		hinstance, ncmdshow, L"SSTExampleOpenGL", L"OpenGL Test Window", state,
		{InitGl, ResizeGl, RenderFrame, ShutdownGl}, CS_OWNDC
	);
}
