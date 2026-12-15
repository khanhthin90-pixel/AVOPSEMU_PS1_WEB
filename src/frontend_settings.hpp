#pragma once
#include "keyboard_pad.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace avopsui {

enum class Theme : unsigned { Dark, Light, Amoled };

struct Preferences {
	Theme theme=Theme::Dark;
	unsigned accent=0;
	unsigned font_size=16;
	bool show_toolbar=true,show_status=true,show_fps=true,show_sidebar=true,show_debugger=false;
	bool limit_speed=true,pace_device_clock=true,muted=false,wasd_profile=false,neutral_opposites=false;
	bool stretch_screen=false,fullscreen=false;
	bool hardware_presenter=false; // GPU-only rendering on Direct3D 11 (key HardwarePresenter kept for old profiles); applies to the next game start
	unsigned hardware_filter=0; // D3D11 only: 0 nearest, 1 sharp bilinear, 2 bilinear
	bool hardware_scanlines=false,integer_scaling=false;
	bool force_non_ps1_disc=false; // GetID reports a licensed disc so the BIOS accepts non-PS1 / unlicensed images
	bool cpu_profiler_enabled=false,cpu_trace_enabled=false;
	unsigned cpu_profile_sample_interval=4096,cpu_trace_buffer_size=128;
	bool cpu_break_on_reserved=false,cpu_break_on_exception=false,cpu_pc_breakpoint_enabled=false,cpu_diagnostic_logging=false;
	bool cpu_jit=false;
	bool cpu_fast_run=true; // Cpu::run batched device ticks; the profiler and debugger breaks always use exact stepping
	uint32_t cpu_pc_breakpoint_address=0;
	unsigned window_width=1440,window_height=900;
	bool window_maximized=false;
	std::wstring bios_path;
	std::array<unsigned,16> keyboard_keys=ps1::KeyboardPad::defaults;
};

struct PreferenceLoadResult {
	Preferences value{};
	bool found=false,migrated=false;
	std::wstring error;
};

std::filesystem::path user_preferences_path();
PreferenceLoadResult read_preferences(const std::filesystem::path& path,const std::filesystem::path& legacy_keyboard_path={});
bool write_preferences(const std::filesystem::path& path,const Preferences& value,std::wstring& error);
bool validate_preferences(const Preferences& value,std::wstring& error);
void restore_cpu_defaults(Preferences& value);

}