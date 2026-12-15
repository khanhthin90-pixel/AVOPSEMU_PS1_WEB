#include "frontend_settings.hpp"
#include <windows.h>
#include <algorithm>
#include <cerrno>
#include <cwchar>
#include <cwctype>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace avopsui {
namespace {
constexpr unsigned current_schema=2;
constexpr wchar_t missing_value[]={1,0};
constexpr unsigned cpu_profile_intervals[]={64,256,1024,4096,16384,65536};
constexpr unsigned cpu_trace_sizes[]={128,512,2048,8192,16384};

template<std::size_t N> bool includes(const unsigned (&options)[N],unsigned value){
	for(unsigned option:options)if(option==value)return true;
	return false;
}

std::wstring win_error(const wchar_t* operation,DWORD code){
	return std::wstring(operation)+L" failed (Windows error "+std::to_wstring(code)+L").";
}

bool file_exists(const std::filesystem::path& path){
	const DWORD attributes=GetFileAttributesW(path.c_str());
	return attributes!=INVALID_FILE_ATTRIBUTES&&!(attributes&FILE_ATTRIBUTE_DIRECTORY);
}

bool read_text(const std::filesystem::path& path,const wchar_t* section,const wchar_t* key,std::wstring& value,bool& present,std::wstring& error){
	std::vector<wchar_t> buffer(32768);
	const DWORD length=GetPrivateProfileStringW(section,key,missing_value,buffer.data(),static_cast<DWORD>(buffer.size()),path.c_str());
	if(length>=buffer.size()-1){error=std::wstring(L"Configuration value is too long: ")+section+L"/"+key;return false;}
	present=!(buffer[0]==missing_value[0]&&buffer[1]==L'\0');
	value.assign(buffer.data(),length);
	return true;
}

bool read_unsigned(const std::filesystem::path& path,const wchar_t* section,const wchar_t* key,unsigned fallback,unsigned minimum,unsigned maximum,unsigned& value,std::wstring& error){
	std::wstring text;bool present=false;
	if(!read_text(path,section,key,text,present,error))return false;
	if(!present){value=fallback;return true;}
	if(text.empty()){error=std::wstring(L"Empty numeric setting: ")+section+L"/"+key;return false;}
	if(!std::all_of(text.begin(),text.end(),[](wchar_t ch){return ch>=L'0'&&ch<=L'9';})){error=std::wstring(L"Invalid setting value: ")+section+L"/"+key;return false;}
	wchar_t* end=nullptr;errno=0;const unsigned long parsed=std::wcstoul(text.c_str(),&end,10);
	if(errno||end==text.c_str()||*end||parsed<minimum||parsed>maximum){error=std::wstring(L"Invalid setting value: ")+section+L"/"+key;return false;}
	value=static_cast<unsigned>(parsed);
	return true;
}

bool read_boolean(const std::filesystem::path& path,const wchar_t* section,const wchar_t* key,bool fallback,bool& value,std::wstring& error){
	unsigned parsed=0;
	if(!read_unsigned(path,section,key,fallback?1u:0u,0,1,parsed,error))return false;
	value=parsed!=0;
	return true;
}

bool read_keyboard(const std::filesystem::path& path,Preferences& value,std::wstring& error){
	if(!read_boolean(path,L"Keyboard",L"Wasd",false,value.wasd_profile,error)||
	   !read_boolean(path,L"Keyboard",L"NeutralOpposites",false,value.neutral_opposites,error))return false;
	for(unsigned key=0;key<value.keyboard_keys.size();key++){
		const auto name=L"Key"+std::to_wstring(key);
		if(!read_unsigned(path,L"Keyboard",name.c_str(),value.keyboard_keys[key],0,255,value.keyboard_keys[key],error))return false;
	}
	return true;
}

bool write_profile_value(const std::filesystem::path& path,const wchar_t* section,const wchar_t* key,const std::wstring& value,std::wstring& error){
	if(WritePrivateProfileStringW(section,key,value.c_str(),path.c_str()))return true;
	error=win_error(L"WritePrivateProfileStringW",GetLastError());
	return false;
}

}

std::filesystem::path user_preferences_path(){
	wchar_t directory[32768]{};const DWORD length=GetEnvironmentVariableW(L"LOCALAPPDATA",directory,static_cast<DWORD>(sizeof(directory)/sizeof(directory[0])));
	if(!length||length>=sizeof(directory)/sizeof(directory[0]))throw std::runtime_error("LOCALAPPDATA is unavailable or too long");
	const auto root=std::filesystem::path(directory)/L"AVOPSEMU";std::error_code error;std::filesystem::create_directories(root,error);
	if(error)throw std::runtime_error("Cannot create AVOPSEMU user-data directory: "+error.message());
	return root/L"settings.ini";
}

bool validate_preferences(const Preferences& value,std::wstring& error){
	error.clear();
	if(static_cast<unsigned>(value.theme)>static_cast<unsigned>(Theme::Amoled)){error=L"Theme value is outside the supported range.";return false;}
	if(value.hardware_filter>2){error=L"Hardware filter is outside the supported range.";return false;}
	if(value.accent>3){error=L"Accent color is outside the supported range.";return false;}
	if(value.font_size<12||value.font_size>24||(value.font_size&1)){error=L"Font size must be an even value from 12 to 24.";return false;}
	if(value.window_width<1040||value.window_width>8192||value.window_height<780||value.window_height>8192){error=L"Saved window dimensions are outside the supported range.";return false;}
	if(!includes(cpu_profile_intervals,value.cpu_profile_sample_interval)){error=L"CPU profile sample interval is outside the supported choices.";return false;}
	if(!includes(cpu_trace_sizes,value.cpu_trace_buffer_size)){error=L"CPU trace buffer size is outside the supported choices.";return false;}
	if(value.cpu_pc_breakpoint_address&3){error=L"CPU PC breakpoint address must be 4-byte aligned.";return false;}
	if(value.bios_path.find_first_of(L"\r\n")!=std::wstring::npos){error=L"BIOS path contains an invalid line break.";return false;}
	for(unsigned i=0;i<value.keyboard_keys.size();i++){
		const unsigned key=value.keyboard_keys[i];
		if(key>255||key==0x1b||key==0x12||(i==1||i==2)&&key){error=L"Keyboard mapping contains an unsupported virtual key.";return false;}
		if(key)for(unsigned j=0;j<i;j++)if(value.keyboard_keys[j]==key){error=L"Keyboard mapping contains duplicate keys.";return false;}
	}
	return true;
}

void restore_cpu_defaults(Preferences& value){
	const Preferences defaults{};
	value.cpu_profiler_enabled=defaults.cpu_profiler_enabled;
	value.cpu_profile_sample_interval=defaults.cpu_profile_sample_interval;
	value.cpu_trace_enabled=defaults.cpu_trace_enabled;
	value.cpu_trace_buffer_size=defaults.cpu_trace_buffer_size;
	value.cpu_break_on_reserved=defaults.cpu_break_on_reserved;
	value.cpu_break_on_exception=defaults.cpu_break_on_exception;
	value.cpu_pc_breakpoint_enabled=defaults.cpu_pc_breakpoint_enabled;
	value.cpu_pc_breakpoint_address=defaults.cpu_pc_breakpoint_address;
	value.cpu_diagnostic_logging=defaults.cpu_diagnostic_logging;
	value.cpu_fast_run=defaults.cpu_fast_run;
	value.cpu_jit=defaults.cpu_jit;
}

PreferenceLoadResult read_preferences(const std::filesystem::path& path,const std::filesystem::path& legacy_keyboard_path){
	PreferenceLoadResult result;
	std::filesystem::path source=path;
	if(!file_exists(path)){
		if(legacy_keyboard_path.empty()||!file_exists(legacy_keyboard_path))return result;
		source=legacy_keyboard_path;result.migrated=true;
		if(!read_keyboard(source,result.value,result.error))return result;
		std::wstring validation;if(!validate_preferences(result.value,validation))result.error=validation;
		return result;
	}
	result.found=true;unsigned version=0;
	if(!read_unsigned(source,L"Meta",L"SchemaVersion",0,0,100,version,result.error))return result;
	if(version>current_schema){result.error=L"Settings schema is newer than this AVOPSEMU build.";return result;}
	if(version<current_schema)result.migrated=true;
	Preferences candidate{};
	if(version>=1){
		unsigned value=0;
		if(!read_unsigned(source,L"UI",L"Theme",static_cast<unsigned>(candidate.theme),0,2,value,result.error))return result;candidate.theme=static_cast<Theme>(value);
		if(!read_unsigned(source,L"UI",L"Accent",candidate.accent,0,3,candidate.accent,result.error)||
		   !read_unsigned(source,L"UI",L"FontSize",candidate.font_size,12,24,candidate.font_size,result.error)||
		   !read_boolean(source,L"UI",L"ShowToolbar",candidate.show_toolbar,candidate.show_toolbar,result.error)||
		   !read_boolean(source,L"UI",L"ShowStatus",candidate.show_status,candidate.show_status,result.error)||
		   !read_boolean(source,L"UI",L"ShowFps",candidate.show_fps,candidate.show_fps,result.error)||
		   !read_boolean(source,L"UI",L"ShowSidebar",candidate.show_sidebar,candidate.show_sidebar,result.error)||
		   !read_boolean(source,L"UI",L"ShowDebugger",candidate.show_debugger,candidate.show_debugger,result.error)||
		   !read_boolean(source,L"UI",L"StretchScreen",candidate.stretch_screen,candidate.stretch_screen,result.error)||
		   !read_boolean(source,L"UI",L"HardwarePresenter",candidate.hardware_presenter,candidate.hardware_presenter,result.error)||
		   !read_unsigned(source,L"UI",L"HardwareFilter",candidate.hardware_filter,0,2,candidate.hardware_filter,result.error)||
		   !read_boolean(source,L"UI",L"HardwareScanlines",candidate.hardware_scanlines,candidate.hardware_scanlines,result.error)||
		   !read_boolean(source,L"UI",L"IntegerScaling",candidate.integer_scaling,candidate.integer_scaling,result.error)||
		   !read_boolean(source,L"Hardware",L"LimitSpeed",candidate.limit_speed,candidate.limit_speed,result.error)||
		   !read_boolean(source,L"Hardware",L"PaceByDeviceClock",candidate.pace_device_clock,candidate.pace_device_clock,result.error)||
		   !read_boolean(source,L"Hardware",L"ForceNonPs1Disc",candidate.force_non_ps1_disc,candidate.force_non_ps1_disc,result.error)||
		   !read_boolean(source,L"Hardware",L"Muted",candidate.muted,candidate.muted,result.error)||
		   !read_unsigned(source,L"Window",L"Width",candidate.window_width,1040,8192,candidate.window_width,result.error)||
		   !read_unsigned(source,L"Window",L"Height",candidate.window_height,780,8192,candidate.window_height,result.error)||
		   !read_boolean(source,L"Window",L"Maximized",candidate.window_maximized,candidate.window_maximized,result.error)||
		   !read_boolean(source,L"Window",L"Fullscreen",candidate.fullscreen,candidate.fullscreen,result.error)||
		   !read_keyboard(source,candidate,result.error))return result;
		bool present=false;if(!read_text(source,L"Hardware",L"BiosPath",candidate.bios_path,present,result.error))return result;
		if(version>=2){
			unsigned breakpoint_address=0;
			if(!read_boolean(source,L"CPU",L"ProfilerEnabled",candidate.cpu_profiler_enabled,candidate.cpu_profiler_enabled,result.error)||
			   !read_unsigned(source,L"CPU",L"ProfileSampleInterval",candidate.cpu_profile_sample_interval,64,65536,candidate.cpu_profile_sample_interval,result.error)||
			   !read_boolean(source,L"CPU",L"InstructionTraceEnabled",candidate.cpu_trace_enabled,candidate.cpu_trace_enabled,result.error)||
			   !read_unsigned(source,L"CPU",L"TraceBufferSize",candidate.cpu_trace_buffer_size,128,16384,candidate.cpu_trace_buffer_size,result.error)||
			   !read_boolean(source,L"CPU",L"BreakOnReservedInstruction",candidate.cpu_break_on_reserved,candidate.cpu_break_on_reserved,result.error)||
			   !read_boolean(source,L"CPU",L"BreakOnException",candidate.cpu_break_on_exception,candidate.cpu_break_on_exception,result.error)||
			   !read_boolean(source,L"CPU",L"PCBreakpointEnabled",candidate.cpu_pc_breakpoint_enabled,candidate.cpu_pc_breakpoint_enabled,result.error)||
			   !read_unsigned(source,L"CPU",L"PCBreakpointAddress",0,0,0xffffffffu,breakpoint_address,result.error)||
			   !read_boolean(source,L"CPU",L"DiagnosticLogging",candidate.cpu_diagnostic_logging,candidate.cpu_diagnostic_logging,result.error)||
			   !read_boolean(source,L"CPU",L"Jit",candidate.cpu_jit,candidate.cpu_jit,result.error)||
			   !read_boolean(source,L"CPU",L"FastRun",candidate.cpu_fast_run,candidate.cpu_fast_run,result.error))return result;
			candidate.cpu_pc_breakpoint_address=breakpoint_address;
		}
	}else if(!read_keyboard(source,candidate,result.error))return result;
	std::wstring validation;if(!validate_preferences(candidate,validation)){result.error=validation;return result;}
	result.value=std::move(candidate);return result;
}

bool write_preferences(const std::filesystem::path& path,const Preferences& value,std::wstring& error){
	error.clear();if(path.empty()){error=L"Settings path is empty.";return false;}
	if(!validate_preferences(value,error))return false;
	std::error_code filesystem_error;if(!path.parent_path().empty())std::filesystem::create_directories(path.parent_path(),filesystem_error);
	if(filesystem_error){const auto message=filesystem_error.message();error=L"Cannot create settings directory: "+std::wstring(message.begin(),message.end());return false;}
	auto temporary=path;temporary+=L".tmp";
	if(!DeleteFileW(temporary.c_str())){const DWORD code=GetLastError();if(code!=ERROR_FILE_NOT_FOUND){error=win_error(L"Delete stale settings temporary",code);return false;}}
	const auto number=[](unsigned n){return std::to_wstring(n);};
	const auto boolean=[](bool b){return std::wstring(b?L"1":L"0");};
	auto put=[&](const wchar_t* section,const wchar_t* key,const std::wstring& text){return write_profile_value(temporary,section,key,text,error);};
	if(!put(L"Meta",L"SchemaVersion",number(current_schema))||
	   !put(L"UI",L"Theme",number(static_cast<unsigned>(value.theme)))||!put(L"UI",L"Accent",number(value.accent))||!put(L"UI",L"FontSize",number(value.font_size))||
	   !put(L"UI",L"ShowToolbar",boolean(value.show_toolbar))||!put(L"UI",L"ShowStatus",boolean(value.show_status))||!put(L"UI",L"ShowFps",boolean(value.show_fps))||!put(L"UI",L"ShowSidebar",boolean(value.show_sidebar))||!put(L"UI",L"ShowDebugger",boolean(value.show_debugger))||!put(L"UI",L"StretchScreen",boolean(value.stretch_screen))||!put(L"UI",L"HardwarePresenter",boolean(value.hardware_presenter))||!put(L"UI",L"HardwareFilter",number(value.hardware_filter))||!put(L"UI",L"HardwareScanlines",boolean(value.hardware_scanlines))||!put(L"UI",L"IntegerScaling",boolean(value.integer_scaling))||
	   !put(L"CPU",L"ProfilerEnabled",boolean(value.cpu_profiler_enabled))||!put(L"CPU",L"ProfileSampleInterval",number(value.cpu_profile_sample_interval))||!put(L"CPU",L"InstructionTraceEnabled",boolean(value.cpu_trace_enabled))||!put(L"CPU",L"TraceBufferSize",number(value.cpu_trace_buffer_size))||
	   !put(L"CPU",L"BreakOnReservedInstruction",boolean(value.cpu_break_on_reserved))||!put(L"CPU",L"BreakOnException",boolean(value.cpu_break_on_exception))||!put(L"CPU",L"PCBreakpointEnabled",boolean(value.cpu_pc_breakpoint_enabled))||!put(L"CPU",L"PCBreakpointAddress",number(value.cpu_pc_breakpoint_address))||!put(L"CPU",L"DiagnosticLogging",boolean(value.cpu_diagnostic_logging))||!put(L"CPU",L"Jit",boolean(value.cpu_jit))||!put(L"CPU",L"FastRun",boolean(value.cpu_fast_run))||
	   !put(L"Hardware",L"LimitSpeed",boolean(value.limit_speed))||!put(L"Hardware",L"PaceByDeviceClock",boolean(value.pace_device_clock))||!put(L"Hardware",L"ForceNonPs1Disc",boolean(value.force_non_ps1_disc))||!put(L"Hardware",L"Muted",boolean(value.muted))||!put(L"Hardware",L"BiosPath",value.bios_path)||
	   !put(L"Keyboard",L"Wasd",boolean(value.wasd_profile))||!put(L"Keyboard",L"NeutralOpposites",boolean(value.neutral_opposites))||
	   !put(L"Window",L"Width",number(value.window_width))||!put(L"Window",L"Height",number(value.window_height))||!put(L"Window",L"Maximized",boolean(value.window_maximized))||!put(L"Window",L"Fullscreen",boolean(value.fullscreen)))return false;
	for(unsigned i=0;i<value.keyboard_keys.size();i++)if(!put(L"Keyboard",(L"Key"+std::to_wstring(i)).c_str(),number(value.keyboard_keys[i])))return false;
	if(!WritePrivateProfileStringW(nullptr,nullptr,nullptr,temporary.c_str())){
		const DWORD code=GetLastError();
		if(!file_exists(temporary)){error=win_error(L"Flush settings profile",code);return false;}
	}
	HANDLE file=CreateFileW(temporary.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
	if(file==INVALID_HANDLE_VALUE){error=win_error(L"Open settings temporary for flush",GetLastError());return false;}
	const BOOL flushed=FlushFileBuffers(file);const DWORD flush_error=flushed?ERROR_SUCCESS:GetLastError();CloseHandle(file);
	if(!flushed){error=win_error(L"FlushFileBuffers settings",flush_error);return false;}
	if(!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){error=win_error(L"Atomically replace settings",GetLastError());return false;}
	return true;
}

}