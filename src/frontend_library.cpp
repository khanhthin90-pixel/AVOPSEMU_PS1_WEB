#include "frontend_library.hpp"
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstring>
#include <cwctype>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace avopsui {
namespace {
constexpr uint64_t maximum_library_bytes=32ull*1024*1024;
constexpr unsigned maximum_games=4096;

uint64_t utc_seconds(){
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

std::wstring windows_error(const wchar_t* operation,DWORD code){
	return std::wstring(operation)+L" failed (Windows error "+std::to_wstring(code)+L").";
}

bool same_path(const std::filesystem::path& left,const std::filesystem::path& right){
	const auto a=left.wstring(),b=right.wstring();
	return CompareStringOrdinal(a.c_str(),static_cast<int>(a.size()),b.c_str(),static_cast<int>(b.size()),TRUE)==CSTR_EQUAL;
}

std::filesystem::path absolute_path(const std::filesystem::path& path,std::wstring& error){
	std::error_code filesystem_error;
	auto result=std::filesystem::absolute(path,filesystem_error);
	if(filesystem_error){const auto text=filesystem_error.message();error=L"Could not resolve game path: "+std::wstring(text.begin(),text.end());return {};}
	return result.lexically_normal();
}

bool utf8_from_wide(const std::wstring& value,std::string& result){
	if(value.empty()){result.clear();return true;}
	const int size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
	if(size<=0)return false;
	result.resize(static_cast<size_t>(size));
	return WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),size,nullptr,nullptr)==size;
}

bool wide_from_utf8(const std::string& value,std::wstring& result){
	if(value.empty()){result.clear();return true;}
	const int size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
	if(size<=0)return false;
	result.resize(static_cast<size_t>(size));
	return MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),size)==size;
}

std::string encode_field(const std::wstring& value){
	std::string utf8;
	if(!utf8_from_wide(value,utf8))throw std::runtime_error("A library field contains invalid UTF-16.");
	static constexpr char hex[]="0123456789ABCDEF";
	std::string encoded;encoded.reserve(utf8.size());
	for(unsigned char byte:utf8){
		if((byte>='a'&&byte<='z')||(byte>='A'&&byte<='Z')||(byte>='0'&&byte<='9')||byte=='-'||byte=='_'||byte=='.'||byte=='~')encoded.push_back(static_cast<char>(byte));
		else{encoded.push_back('%');encoded.push_back(hex[byte>>4]);encoded.push_back(hex[byte&15]);}
	}
	return encoded;
}

unsigned hex_value(char value){
	if(value>='0'&&value<='9')return static_cast<unsigned>(value-'0');
	if(value>='A'&&value<='F')return static_cast<unsigned>(value-'A'+10);
	if(value>='a'&&value<='f')return static_cast<unsigned>(value-'a'+10);
	return 16;
}

std::wstring decode_field(const std::string& value){
	std::string utf8;utf8.reserve(value.size());
	for(size_t i=0;i<value.size();i++){
		if(value[i]!='%'){utf8.push_back(value[i]);continue;}
		if(i+2>=value.size())throw std::runtime_error("Truncated percent escape in game library.");
		const unsigned high=hex_value(value[i+1]),low=hex_value(value[i+2]);
		if(high>15||low>15)throw std::runtime_error("Invalid percent escape in game library.");
		utf8.push_back(static_cast<char>((high<<4)|low));i+=2;
	}
	std::wstring result;if(!wide_from_utf8(utf8,result))throw std::runtime_error("Game library contains invalid UTF-8.");
	return result;
}

std::vector<std::string> split_fields(const std::string& line){
	std::vector<std::string> fields;size_t first=0;
	for(;;){const size_t end=line.find('\t',first);fields.push_back(line.substr(first,end==std::string::npos?end:end-first));if(end==std::string::npos)break;first=end+1;}
	return fields;
}

uint64_t parse_number(const std::string& value,uint64_t maximum){
	uint64_t result=0;
	const auto parsed=std::from_chars(value.data(),value.data()+value.size(),result,10);
	if(value.empty()||parsed.ec!=std::errc{}||parsed.ptr!=value.data()+value.size()||result>maximum)throw std::runtime_error("Invalid numeric value in game library.");
	return result;
}

bool write_atomic(const std::filesystem::path& path,const std::string& contents,std::wstring& error){
	if(contents.size()>maximum_library_bytes){error=L"Game library exceeded the 32 MiB safety limit.";return false;}
	std::error_code filesystem_error;
	if(!path.parent_path().empty())std::filesystem::create_directories(path.parent_path(),filesystem_error);
	if(filesystem_error){const auto text=filesystem_error.message();error=L"Could not create game-library directory: "+std::wstring(text.begin(),text.end());return false;}
	auto temporary=path;temporary+=L".tmp";
	HANDLE file=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
	if(file==INVALID_HANDLE_VALUE){error=windows_error(L"Create game-library temporary",GetLastError());return false;}
	DWORD written=0;const DWORD requested=static_cast<DWORD>(contents.size());
	const BOOL write_ok=WriteFile(file,contents.data(),requested,&written,nullptr);
	const DWORD write_error=write_ok?ERROR_SUCCESS:GetLastError();
	if(!write_ok||written!=requested){CloseHandle(file);DeleteFileW(temporary.c_str());error=windows_error(L"Write game library",write_ok?ERROR_WRITE_FAULT:write_error);return false;}
	if(!FlushFileBuffers(file)){const DWORD code=GetLastError();CloseHandle(file);DeleteFileW(temporary.c_str());error=windows_error(L"Flush game library",code);return false;}
	if(!CloseHandle(file)){const DWORD code=GetLastError();DeleteFileW(temporary.c_str());error=windows_error(L"Close game library",code);return false;}
	if(!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){const DWORD code=GetLastError();DeleteFileW(temporary.c_str());error=windows_error(L"Replace game library",code);return false;}
	return true;
}

std::wstring region_title(unsigned region){
	switch(region){case 1:return L"USA (SYSTEM.CNF metadata)";case 2:return L"Europe (SYSTEM.CNF metadata)";case 3:return L"Japan (SYSTEM.CNF metadata)";default:return L"Unknown / unlicensed";}
}

}

GameLibrary::GameLibrary(std::filesystem::path database_path):database_path_(std::move(database_path)){}

bool GameLibrary::load(std::wstring& error){
	error.clear();const DWORD attributes=GetFileAttributesW(database_path_.c_str());
	if(attributes==INVALID_FILE_ATTRIBUTES){const DWORD code=GetLastError();if(code==ERROR_FILE_NOT_FOUND||code==ERROR_PATH_NOT_FOUND){entries_.clear();active_path_.clear();state_=GamePlayState::Stopped;return true;}error=windows_error(L"Inspect game library",code);return false;}
	if(attributes&FILE_ATTRIBUTE_DIRECTORY){error=L"Game-library path is a directory.";return false;}
	std::error_code filesystem_error;const auto size=std::filesystem::file_size(database_path_,filesystem_error);
	if(filesystem_error||size>maximum_library_bytes){error=filesystem_error?L"Could not inspect game-library size.":L"Game library exceeds the 32 MiB safety limit.";return false;}
	std::ifstream input(database_path_,std::ios::binary);if(!input){error=L"Could not open game library for reading.";return false;}
	std::string contents(static_cast<size_t>(size),'\0');if(size&&!input.read(contents.data(),static_cast<std::streamsize>(size))){error=L"Could not read the complete game library.";return false;}
	std::istringstream lines(contents);std::string line;if(!std::getline(lines,line)){error=L"Game library is empty.";return false;}if(!line.empty()&&line.back()=='\r')line.pop_back();
	if(line!="AVOPSEMU_GAME_LIBRARY\t1"){error=L"Unsupported game-library schema.";return false;}
	std::vector<GameEntry> loaded;GameEntry current;bool in_game=false;unsigned line_number=1;uint64_t expected_sessions=0;
	try{
		while(std::getline(lines,line)){
			++line_number;if(!line.empty()&&line.back()=='\r')line.pop_back();if(line.empty())continue;
			const auto fields=split_fields(line);
			if(fields[0]=="GAME"){
				if(in_game||fields.size()!=12||loaded.size()>=maximum_games)throw std::runtime_error("Malformed or excessive GAME record.");
				current=GameEntry{};current.path=decode_field(fields[1]);current.title=decode_field(fields[2]);current.serial=decode_field(fields[3]);current.region=decode_field(fields[4]);current.cover_path=decode_field(fields[5]);
				current.play_seconds=parse_number(fields[6],std::numeric_limits<uint64_t>::max());current.last_played_utc=parse_number(fields[7],std::numeric_limits<uint64_t>::max());
				const auto overrides=parse_number(fields[8],1),limit=parse_number(fields[9],1),muted=parse_number(fields[10],1);
				current.has_host_overrides=overrides!=0;current.limit_speed=limit!=0;current.muted=muted!=0;
				if(!current.path.is_absolute()||current.title.empty())throw std::runtime_error("GAME record has an invalid path or empty title.");
				expected_sessions=parse_number(fields[11],100000);current.sessions.reserve(static_cast<size_t>(expected_sessions));in_game=true;
			}else if(fields[0]=="SESSION"){
				if(!in_game||fields.size()!=3||current.sessions.size()>=expected_sessions)throw std::runtime_error("Malformed SESSION record.");
				current.sessions.push_back({parse_number(fields[1],std::numeric_limits<uint64_t>::max()),parse_number(fields[2],std::numeric_limits<uint64_t>::max())});
			}else if(fields[0]=="ENDGAME"){
				if(!in_game||fields.size()!=1)throw std::runtime_error("Unexpected ENDGAME record.");
				if(current.sessions.size()!=expected_sessions)throw std::runtime_error("Game session count does not match its GAME record.");
				loaded.push_back(std::move(current));current=GameEntry{};in_game=false;
			}else throw std::runtime_error("Unknown record in game library.");
		}
		if(in_game)throw std::runtime_error("Missing ENDGAME record.");
		if(loaded.size()>maximum_games)throw std::runtime_error("Game library has too many entries.");
		for(size_t i=0;i<loaded.size();i++)for(size_t j=0;j<i;j++)if(same_path(loaded[i].path,loaded[j].path))throw std::runtime_error("Duplicate path in game library.");
	}catch(const std::exception& parse_error){error=L"Game library line "+std::to_wstring(line_number)+L": "+std::wstring(parse_error.what(),parse_error.what()+std::strlen(parse_error.what()));return false;}
	entries_=std::move(loaded);active_path_.clear();state_=GamePlayState::Stopped;return true;
}

bool GameLibrary::save(std::wstring& error) const{
	error.clear();std::ostringstream output;output<<"AVOPSEMU_GAME_LIBRARY\t1\n";
	try{
		for(const auto& source:entries_){
			GameEntry entry=source;uint64_t elapsed=0;
			if(state_==GamePlayState::Running&&same_path(active_path_,source.path)){
				const auto duration=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-active_since_).count();if(duration>0)elapsed=static_cast<uint64_t>(duration);
			}
			if(elapsed>std::numeric_limits<uint64_t>::max()-entry.play_seconds)entry.play_seconds=std::numeric_limits<uint64_t>::max();else entry.play_seconds+=elapsed;
			output<<"GAME\t"<<encode_field(entry.path.wstring())<<'\t'<<encode_field(entry.title)<<'\t'<<encode_field(entry.serial)<<'\t'<<encode_field(entry.region)<<'\t'<<encode_field(entry.cover_path)<<'\t'<<entry.play_seconds<<'\t'<<entry.last_played_utc<<'\t'<<entry.has_host_overrides<<'\t'<<entry.limit_speed<<'\t'<<entry.muted<<'\t'<<entry.sessions.size()+(elapsed?1:0)<<'\n';
			for(const auto& session:entry.sessions)output<<"SESSION\t"<<session.started_utc<<'\t'<<session.duration_seconds<<'\n';
			if(elapsed)output<<"SESSION\t"<<active_started_utc_<<'\t'<<elapsed<<'\n';
			output<<"ENDGAME\n";
		}
	}catch(const std::exception& serialization_error){error=L"Could not serialize game library: "+std::wstring(serialization_error.what(),serialization_error.what()+std::strlen(serialization_error.what()));return false;}
	return write_atomic(database_path_,output.str(),error);
}

GameEntry* GameLibrary::find_mutable(const std::filesystem::path& path){
	for(auto& entry:entries_)if(same_path(entry.path,path))return &entry;return nullptr;
}

const GameEntry* GameLibrary::find(const std::filesystem::path& path) const{
	for(const auto& entry:entries_)if(same_path(entry.path,path))return &entry;return nullptr;
}

bool GameLibrary::import_game(const std::filesystem::path& path,std::wstring& error){
	error.clear();const auto absolute=absolute_path(path,error);if(absolute.empty())return false;
	const DWORD attributes=GetFileAttributesW(absolute.c_str());if(attributes==INVALID_FILE_ATTRIBUTES){error=windows_error(L"Inspect disc image",GetLastError());return false;}if(attributes&FILE_ATTRIBUTE_DIRECTORY){error=L"Selected game path is a directory.";return false;}
	auto extension=absolute.extension().wstring();std::transform(extension.begin(),extension.end(),extension.begin(),[](wchar_t ch){return static_cast<wchar_t>(std::towupper(ch));});
	if(extension!=L".CUE"&&extension!=L".BIN"&&extension!=L".ISO"){error=L"Game library accepts CUE, BIN, or ISO images only.";return false;}
	if(find(absolute))return true;
	if(entries_.size()>=maximum_games){error=L"Game library reached the 4096-entry limit.";return false;}
	GameEntry entry;entry.path=absolute;entry.title=absolute.stem().wstring();entry.region=L"Not detected";entries_.push_back(std::move(entry));return true;
}

bool GameLibrary::remove_game(const std::filesystem::path& path,std::wstring& error){
	error.clear();auto* entry=find_mutable(path);if(!entry){error=L"Selected game is no longer in the library.";return false;}
	if(state_==GamePlayState::Running&&same_path(active_path_,entry->path)){error=L"Pause or stop this game before removing it from the library.";return false;}
	const auto removed=entry->path;entries_.erase(std::remove_if(entries_.begin(),entries_.end(),[&](const GameEntry& value){return same_path(value.path,removed);}),entries_.end());
	if(same_path(active_path_,removed)){active_path_.clear();state_=GamePlayState::Stopped;}
	return true;
}

bool GameLibrary::update_disc_metadata(const std::filesystem::path& path,const std::string& boot_name,unsigned region,std::wstring& error){
	error.clear();auto absolute=absolute_path(path,error);if(absolute.empty())return false;auto* entry=find_mutable(absolute);if(!entry){if(!import_game(absolute,error))return false;entry=find_mutable(absolute);}if(!entry){error=L"Could not create game-library metadata record.";return false;}
	const size_t separator=boot_name.find_last_of("/\\:");std::string executable=boot_name.substr(separator==std::string::npos?0:separator+1);const size_t version=executable.find(';');if(version!=std::string::npos)executable.resize(version);
	std::transform(executable.begin(),executable.end(),executable.begin(),[](unsigned char ch){return static_cast<char>(std::toupper(ch));});
	if(executable.rfind("SLUS",0)==0||executable.rfind("SCUS",0)==0||executable.rfind("SLES",0)==0||executable.rfind("SCES",0)==0||executable.rfind("SLED",0)==0||executable.rfind("SCED",0)==0||executable.rfind("SLPS",0)==0||executable.rfind("SLPM",0)==0||executable.rfind("SCPS",0)==0){if(!wide_from_utf8(executable,entry->serial)){error=L"Could not decode game code from SYSTEM.CNF.";return false;}}
	else entry->serial.clear();
	entry->region=region_title(region);return true;
}

bool GameLibrary::set_cover(const std::filesystem::path& path,const std::filesystem::path& cover,std::wstring& error){
	error.clear();auto* entry=find_mutable(path);if(!entry){error=L"Selected game is no longer in the library.";return false;}
	if(cover.empty()){entry->cover_path.clear();return true;}
	const auto absolute=absolute_path(cover,error);if(absolute.empty())return false;const DWORD attributes=GetFileAttributesW(absolute.c_str());if(attributes==INVALID_FILE_ATTRIBUTES){error=windows_error(L"Inspect cover image",GetLastError());return false;}if(attributes&FILE_ATTRIBUTE_DIRECTORY){error=L"Cover path is a directory.";return false;}
	entry->cover_path=absolute.wstring();return true;
}

bool GameLibrary::set_host_overrides(const std::filesystem::path& path,bool enabled,bool limit_speed,bool muted,std::wstring& error){
	error.clear();auto* entry=find_mutable(path);if(!entry){error=L"Selected game is no longer in the library.";return false;}entry->has_host_overrides=enabled;entry->limit_speed=limit_speed;entry->muted=muted;return true;
}

void GameLibrary::finish_session(){
	if(state_!=GamePlayState::Running)return;
	const auto elapsed=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-active_since_).count();
	if(elapsed>0){if(auto* entry=find_mutable(active_path_)){const auto duration=static_cast<uint64_t>(elapsed);entry->play_seconds=duration>std::numeric_limits<uint64_t>::max()-entry->play_seconds?std::numeric_limits<uint64_t>::max():entry->play_seconds+duration;entry->sessions.push_back({active_started_utc_,duration});}}
	active_since_={};active_started_utc_=0;
}

void GameLibrary::begin_session(const std::filesystem::path& path){
	auto absolute=path;
	for(const auto& entry:entries_)if(same_path(entry.path,path)){absolute=entry.path;break;}
	if(state_==GamePlayState::Running&&same_path(active_path_,absolute))return;
	if(state_==GamePlayState::Running)finish_session();
	active_path_=absolute;active_since_=std::chrono::steady_clock::now();active_started_utc_=utc_seconds();state_=GamePlayState::Running;
	if(auto* entry=find_mutable(active_path_))entry->last_played_utc=active_started_utc_;
}

void GameLibrary::pause_session(){
	if(state_==GamePlayState::Running)finish_session();if(!active_path_.empty())state_=GamePlayState::Paused;
}

void GameLibrary::stop_session(){
	if(state_==GamePlayState::Running)finish_session();state_=GamePlayState::Stopped;
}

GamePlayState GameLibrary::state(const std::filesystem::path& path) const{
	return !active_path_.empty()&&same_path(active_path_,path)?state_:GamePlayState::Stopped;
}

uint64_t GameLibrary::playtime_seconds(const GameEntry& entry) const{
	if(state_!=GamePlayState::Running||!same_path(active_path_,entry.path))return entry.play_seconds;
	const auto elapsed=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-active_since_).count();
	const auto duration=elapsed>0?static_cast<uint64_t>(elapsed):0;return duration>std::numeric_limits<uint64_t>::max()-entry.play_seconds?std::numeric_limits<uint64_t>::max():entry.play_seconds+duration;
}

}