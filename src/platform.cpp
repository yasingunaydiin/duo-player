// The services melonDS needs from its host: files, threads, timing and saves.
// Features this app doesn't have (wifi, camera, microphone, add-ons) are inert.
#include "Platform.h"
#include "SPI_Firmware.h"
#include "emulator.h"
#include "host.h"

#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>

namespace melonDS::Platform {

void SignalStop(StopReason, void* user) { if (user) ((Emulator*)user)->onStop(); }

// --- Files ---
static FILE* F(FileHandle* f) { return (FILE*)f; }

FileHandle* OpenFile(const std::string& path, FileMode mode) {
    bool exists = access(path.c_str(), F_OK) == 0;
    if ((mode & NoCreate) && !exists) return nullptr;
    std::string m;
    if (mode & Append) m = "a";
    else if (!(mode & Write)) m = "r";
    else m = ((mode & Preserve) && exists) ? "r+" : "w";
    if ((mode & ReadWrite) == ReadWrite && m.back() != '+') m += "+";
    if (!(mode & Text)) m += "b";
    return (FileHandle*)fopen(path.c_str(), m.c_str());
}
std::string GetLocalFilePath(const std::string& name) { return name; }
FileHandle* OpenLocalFile(const std::string& p, FileMode m) { return OpenFile(GetLocalFilePath(p), m); }
bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }
bool LocalFileExists(const std::string& p) { return FileExists(GetLocalFilePath(p)); }
bool CheckFileWritable(const std::string& p) { return access(p.c_str(), W_OK) == 0; }
bool CheckLocalFileWritable(const std::string& p) { return CheckFileWritable(GetLocalFilePath(p)); }
bool CloseFile(FileHandle* f) { return fclose(F(f)) == 0; }
bool IsEndOfFile(FileHandle* f) { return feof(F(f)); }
bool FileReadLine(char* s, int n, FileHandle* f) { return fgets(s, n, F(f)); }
u64 FilePosition(FileHandle* f) { return ftello(F(f)); }
bool FileSeek(FileHandle* f, s64 off, FileSeekOrigin o) {
    int w = o == FileSeekOrigin::Start ? SEEK_SET : o == FileSeekOrigin::Current ? SEEK_CUR : SEEK_END;
    return fseeko(F(f), off, w) == 0;
}
void FileRewind(FileHandle* f) { rewind(F(f)); }
u64 FileRead(void* d, u64 size, u64 n, FileHandle* f) { return fread(d, size, n, F(f)); }
bool FileFlush(FileHandle* f) { return fflush(F(f)) == 0; }
u64 FileWrite(const void* d, u64 size, u64 n, FileHandle* f) { return fwrite(d, size, n, F(f)); }
u64 FileWriteFormatted(FileHandle* f, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    int n = vfprintf(F(f), fmt, a);
    va_end(a);
    return n < 0 ? 0 : n;
}
u64 FileLength(FileHandle* f) {
    off_t at = ftello(F(f));
    fseeko(F(f), 0, SEEK_END);
    off_t len = ftello(F(f));
    fseeko(F(f), at, SEEK_SET);
    return len;
}

void Log(LogLevel level, const char* fmt, ...) {
    if (level < Warn) return;
    va_list a;
    va_start(a, fmt);
    vfprintf(stderr, fmt, a);
    va_end(a);
}

// --- Threads ---
static HostThread* T(Thread* t) { return (HostThread*)t; }
Thread* Thread_Create(std::function<void()> fn) { return (Thread*)threadStart(std::move(fn), CORE_VIDEO); }
void Thread_Wait(Thread* t) { threadJoin(T(t)); }
void Thread_Free(Thread* t) { threadFree(T(t)); }

struct Sem { std::mutex m; std::condition_variable cv; int n = 0; };
static Sem* S(Semaphore* s) { return (Sem*)s; }
Semaphore* Semaphore_Create() { return (Semaphore*)new Sem; }
void Semaphore_Free(Semaphore* s) { delete S(s); }
void Semaphore_Reset(Semaphore* s) { std::lock_guard<std::mutex> l(S(s)->m); S(s)->n = 0; }
void Semaphore_Wait(Semaphore* s) {
    std::unique_lock<std::mutex> l(S(s)->m);
    S(s)->cv.wait(l, [&] { return S(s)->n > 0; });
    S(s)->n--;
}
bool Semaphore_TryWait(Semaphore* s, int ms) {
    std::unique_lock<std::mutex> l(S(s)->m);
    if (!S(s)->cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return S(s)->n > 0; })) return false;
    S(s)->n--;
    return true;
}
void Semaphore_Post(Semaphore* s, int count) {
    std::lock_guard<std::mutex> l(S(s)->m);
    S(s)->n += count;
    S(s)->cv.notify_all();
}

static std::mutex* M(Mutex* m) { return (std::mutex*)m; }
Mutex* Mutex_Create() { return (Mutex*)new std::mutex; }
void Mutex_Free(Mutex* m) { delete M(m); }
void Mutex_Lock(Mutex* m) { M(m)->lock(); }
void Mutex_Unlock(Mutex* m) { M(m)->unlock(); }
bool Mutex_TryLock(Mutex* m) { return M(m)->try_lock(); }

void Sleep(u64 us) { std::this_thread::sleep_for(std::chrono::microseconds(us)); }
u64 GetUSCount() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}
u64 GetMSCount() { return GetUSCount() / 1000; }

// --- Saves ---
void WriteNDSSave(const u8* data, u32 len, u32, u32, void* user) { ((Emulator*)user)->onSave(data, len); }
void WriteGBASave(const u8*, u32, u32, u32, void*) {}
void WriteFirmware(const Firmware& fw, u32, u32, void* user) { ((Emulator*)user)->onFirmware(fw.Buffer(), fw.Length()); }
void WriteDateTime(int, int, int, int, int, int, void*) {}

// --- Not supported ---
void MP_Begin(void*) {}
void MP_End(void*) {}
int MP_SendPacket(u8*, int, u64, void*) { return 0; }
int MP_RecvPacket(u8*, u64*, void*) { return 0; }
int MP_SendCmd(u8*, int, u64, void*) { return 0; }
int MP_SendReply(u8*, int, u64, u16, void*) { return 0; }
int MP_SendAck(u8*, int, u64, void*) { return 0; }
int MP_RecvHostPacket(u8*, u64*, void*) { return 0; }
u16 MP_RecvReplies(u8*, u64, u16, void*) { return 0; }
int Net_SendPacket(u8*, int, void*) { return 0; }
int Net_RecvPacket(u8*, void*) { return 0; }
void Camera_Start(int, void*) {}
void Camera_Stop(int, void*) {}
void Camera_CaptureFrame(int, u32*, int, int, bool, void*) {}
void Mic_Start(void*) {}
void Mic_Stop(void*) {}
int Mic_ReadInput(s16*, int, void*) { return 0; }
AACDecoder* AAC_Init() { return nullptr; }
void AAC_DeInit(AACDecoder*) {}
bool AAC_Configure(AACDecoder*, int, int) { return false; }
bool AAC_DecodeFrame(AACDecoder*, const void*, int, void*, int) { return false; }
bool Addon_KeyDown(KeyType, void*) { return false; }
void Addon_RumbleStart(u32, void*) {}
void Addon_RumbleStop(void*) {}
float Addon_MotionQuery(MotionQueryType, void*) { return 0; }
DynamicLibrary* DynamicLibrary_Load(const char*) { return nullptr; }
void DynamicLibrary_Unload(DynamicLibrary*) {}
void* DynamicLibrary_LoadFunction(DynamicLibrary*, const char*) { return nullptr; }

}
