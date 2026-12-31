// the pc sends commands to this. one at a time, and a new connection replaces the last one
#include "server.h"
#include "engine.h"
#include "files.h"
#include "install.h"
#include "nx2-imgui/overlay.h"
#include "remote.h"
#include "scan.h"
#include "trainer.h"
#include <arpa/inet.h>
#ifndef TAL_HOST
#include <kaihen.h>
#endif
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static constexpr u32 FrameMagic = 0x32584E54; // TNX2
static constexpr u32 MaxPayload = 0x40000, MaxDirect = 0x100000;

enum ServerOp : u32
{
    ServerOp_Hello = 100,
    ServerOp_Install,
    ServerOp_Remove,
    ServerOp_ReadDirect,   // address, size
    ServerOp_WriteDirect,  // address. the bytes
    ServerOp_WalkDirect,   // MemoryInfo[], without the heap
    ServerOp_Restart = 107, // the plugin, with the file that is on the sd card now
    ServerOp_LoadTrainer = 110, // 1 to save it for the next time too. the file
    ServerOp_GetTrainer,
    ServerOp_SetOn,        // cheat, on
    ServerOp_SetValue,     // cheat, value, bits
    ServerOp_CloseTrainer, // 1 to delete the file too
    ServerOp_ListFiles = 120, // the path
    ServerOp_ReadFile,     // offset, most bytes. the path. returns the size of the file
    ServerOp_WriteFile,    // offset, 1 for the last part, size of the path. the path, and then the data
    ServerOp_DeleteFile,   // the path
    ServerOp_Screenshot = 130,
    ServerOp_Press,        // buttons, left x, y, right x, y, milliseconds
    ServerOp_RemovePad,
    ServerOp_GetName,      // title
    ServerOp_CloseGame,    // its process, from hello
    ServerOp_ListProcesses, // process and title of each
    ServerOp_ListPads,
    ServerOp_ScanStart = 140, // type, 0 or 1 for unknown values, low or 1 for only low ones, high, step, regions. ranges
    ServerOp_ScanNext,     // compare, low, high, 1 for not, 1 to compare with the first
    ServerOp_ScanWork,     // milliseconds
    ServerOp_ScanGo,       // 0 to go back, 1 to go on again
    ServerOp_ScanCancel,
    ServerOp_ScanEnd,
    ServerOp_ScanRead,     // most. TalMatch[]
};

struct Request { u32 Magic, Op, Size, Id; u64 Args[8]; };
struct Reply { u32 Magic, Error, Size, Id; u64 Rets[8]; };

static Mutex       g_Lock;
static ServerState g_State;
alignas(8) static u8 g_Payload[MaxPayload + 1], g_Reply[MaxDirect];

static bool Receive(int socket, void* data, size_t size)
{
    for (size_t done = 0; done < size;)
    {
        const ssize_t part = recv(socket, (u8*)data + done, size - done, 0);
        if (part <= 0)
            return false;
        done += part;
    }
    return true;
}

static bool Send(int socket, const void* data, size_t size)
{
    for (size_t done = 0; done < size;)
    {
        const ssize_t part = send(socket, (const u8*)data + done, size - done, 0);
        if (part <= 0)
            return false;
        done += part;
    }
    return true;
}

static std::string Quote(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text)
        if (c == '"' || c == '\\')
            (out += '\\') += c;
        else if ((u8)c >= 0x20)
            out += c;
    return out + '"';
}

static std::string GetNumber(const char* name, u64 value) { return '"' + std::string(name) + "\":" + std::to_string(value); }

static std::string Hello()
{
    const GameInfo game = Engine_GetInfo();
    std::string name;
    const u64 title = Install_FindTitle(game, &name);
    std::string text = "{\"version\":" + Quote(AppVersion) + ',' + GetNumber("pid", game.Pid) + ',' + GetNumber("program", title) + ",\"name\":" + Quote(name) + ',' +
        GetNumber("error", game.Error) + ",\"message\":" + Quote(GetErrorText(game.Error)) + ',' + GetNumber("result", game.Result) + ',' + GetNumber("scan", 1) + ',' + GetNumber("flow", game.IsFromFlow) + ',' + GetNumber("bits", game.Is32Bit ? 32 : 64) + ",\"build\":" + Quote(game.BuildId) + ',' +
        GetNumber("installed", game.ProgramId != 0 && Install_IsAdded(game.ProgramId)) + ",\"modules\":[";
    for (const ModuleInfo& module : game.Modules)
        text += std::string(&module == &game.Modules[0] ? "" : ",") + '{' + GetNumber("start", module.Start) + ',' + GetNumber("code_end", module.CodeEnd) + ',' + GetNumber("data_start", module.DataStart) + ',' +
            GetNumber("end", module.End) + ",\"build\":" + Quote(module.BuildId) + '}';
    return text + "]}";
}

static std::string GetTrainer()
{
    const TrainerView view = Trainer_Get();
    std::string text = '{' + GetNumber("generation", view.Generation) + ",\"title\":" + Quote(view.Title) + ",\"build\":" + Quote(view.BuildId) + ",\"cheats\":[";
    for (const CheatView& cheat : view.Cheats)
    {
        text += std::string(&cheat == &view.Cheats[0] ? "" : ",") + "{\"name\":" + Quote(cheat.Name) + ',' + GetNumber("on", cheat.IsOn) + ',' + GetNumber("changes_save", cheat.ChangesSave) + ',' +
            GetNumber("applied", cheat.IsApplied) + ",\"error\":" + Quote(cheat.Error) + ",\"values\":[";
        for (const CheatValue& value : cheat.Values)
            text += std::string(&value == &cheat.Values[0] ? "" : ",") + std::to_string(value.Bits);
        text += "]}";
    }
    return text + "]}";
}

static std::string LoadTrainer(const std::string& file, bool saves)
{
    if (const std::string error = Trainer_Load(file); !error.empty())
        return error;
    if (!saves)
        return "";
    std::string name;
    if (const std::string error = Files_SaveCheats(file, &name); !error.empty())
        return "Works now, but wasn't saved: " + error;
    Server_FilesChanged();
    return "";
}

// kaihen ends this process, and starts the file on the sd card
void Server_RestartPlugin()
{
#ifndef TAL_HOST
    svcSleepThread(300000000);
    Service ro, hen;
    Result rc = smGetService(&ro, "ldr:ro");
    if (R_SUCCEEDED(rc))
    {
        rc = kaihenAttachProcess(&ro);
        if (R_SUCCEEDED(rc))
            rc = kaihenOpenHomebrewSession(&ro, &hen);
        serviceClose(&ro);
    }
    if (R_SUCCEEDED(rc))
    {
        // from a newer kaihen.h than that of the devkit: run an action. the first one asks the plugin to end, see OnStop
        struct { char Name[64]; u32 Action, Reserved; } in = { "talnx2", 3, 0 };
        rc = serviceDispatchIn(&hen, 100, in);
        // it closes if this ends too early
        for (int i = 0; R_SUCCEEDED(rc) && i < 70; i++)
            svcSleepThread(100000000);
        // it didn't end by itself. at once, but not in the middle of something in the game
        Engine_Stop();
        in.Action = 5;
        rc = serviceDispatchIn(&hen, 100, in);
        for (int i = 0; R_SUCCEEDED(rc) && i < 100; i++)
            svcSleepThread(100000000);
        Engine_Continue();
        serviceClose(&hen);
    }
    Overlay_Log("can't restart the plugin: 0x%x", rc);
#endif
}

static bool Answer(int socket, const Request& request)
{
    Reply reply = { FrameMagic, TalError_BadArgument, 0, request.Id, {} };
    const auto say = [&](const std::string& text, u32 error)
    {
        reply.Error = error;
        reply.Size = text.size() < sizeof(g_Reply) ? text.size() : sizeof(g_Reply);
        memcpy(g_Reply, text.data(), reply.Size);
    };
    const std::string text((const char*)g_Payload, request.Op >= ServerOp_Hello ? request.Size : 0);
    std::string error;
    const auto say_scan = [&]
    {
        const ScanState state = Scan_GetState();
        say(error, error.empty() ? 0 : TalError_Failed);
        const u64 rets[] = { state.IsRunning, state.Done, state.Total, state.Count, state.IsUnknown, state.CanUndo, state.CanRedo };
        memcpy(reply.Rets, rets, sizeof(rets));
    };
    switch (request.Op)
    {
    case ServerOp_Hello: say(Hello(), 0); break;
    case ServerOp_Install:
    {
        const GameInfo game = Engine_GetInfo();
        // without a restart if possible. rets[1] is 1 if it needs one
        std::string reason;
        if (game.IsFromFlow)
        {
            reason = Install_StartInFlow(&reply.Rets[0]);
            if (reason == StartingText)
            {
                say(reason, TalError_Failed);
                break;
            }
            if (!reason.empty())
                error = Install_AddToFlow(&reply.Rets[0]);
        }
        else
            error = Install_Add(game.ProgramId, request.Args[0] == 32);
        reply.Rets[1] = !game.IsFromFlow || !reason.empty();
        const bool failed = !error.empty();
        if (error.empty())
            error = reason;
        else if (!reason.empty())
            error = reason + ". " + error;
        say(error, failed ? TalError_Failed : 0);
        break;
    }
    case ServerOp_Remove:
        reply.Rets[0] = Install_RemoveAll();
        reply.Error = (s64)reply.Rets[0] < 0 ? TalError_Failed : 0;
        break;
    case ServerOp_ReadDirect:
        if (request.Args[1] <= MaxDirect)
        {
            reply.Error = Engine_ReadDirect(request.Args[0], g_Reply, request.Args[1], &reply.Rets[0]);
            reply.Size = reply.Error == 0 ? request.Args[1] : 0;
        }
        break;
    case ServerOp_WriteDirect: reply.Error = Engine_WriteDirect(request.Args[0], g_Payload, request.Size); break;
    case ServerOp_WalkDirect:
    {
        std::vector<MemoryInfo> regions;
        reply.Error = Engine_WalkDirect(&regions, sizeof(g_Reply) / sizeof(MemoryInfo));
        reply.Size = regions.size() * sizeof(MemoryInfo);
        memcpy(g_Reply, regions.data(), reply.Size);
        break;
    }
    case ServerOp_Restart:
        Remote_RemovePad(); // it would stay there, and nothing could remove it
        // the answer comes first
        reply.Error = 0;
        Send(socket, &reply, sizeof(reply));
        Server_RestartPlugin();
        return false;
    case ServerOp_LoadTrainer:
        error = LoadTrainer(text, request.Args[0] != 0);
        say(error, error.empty() ? 0 : TalError_Failed);
        break;
    case ServerOp_GetTrainer: say(GetTrainer(), 0); break;
    case ServerOp_SetOn: reply.Error = Trainer_SetOn(request.Args[0], request.Args[1] != 0) ? 0 : TalError_BadArgument; break;
    case ServerOp_SetValue: reply.Error = Trainer_SetValue(request.Args[0], request.Args[1], request.Args[2]) ? 0 : TalError_BadArgument; break;
    case ServerOp_CloseTrainer:
        if (const std::string build = Trainer_Get().BuildId; request.Args[0] != 0 && !build.empty())
        {
            int others;
            for (const CheatFile& cheats : Files_FindCheats(build, &others))
                Files_Delete(std::string(CheatFolder) + '/' + cheats.Name);
        }
        Trainer_Unload();
        reply.Error = 0;
        break;
    case ServerOp_ListFiles:
    {
        std::string list;
        error = Files_List(text, &list);
        say(error.empty() ? list : error, error.empty() ? 0 : TalError_Failed);
        if (error.empty() && list.size() > sizeof(g_Reply))
            say("There are too many files in it", TalError_Failed);
        break;
    }
    case ServerOp_ReadFile:
        error = Files_ReadPart(text, request.Args[0], g_Reply, request.Args[1] < MaxDirect ? request.Args[1] : MaxDirect, &reply.Size, &reply.Rets[0]);
        reply.Error = 0;
        if (!error.empty())
            say(error, TalError_Failed);
        break;
    case ServerOp_WriteFile:
        if (request.Args[2] <= request.Size)
        {
            error = Files_WritePart(text.substr(0, request.Args[2]), request.Args[0], g_Payload + request.Args[2], request.Size - request.Args[2], request.Args[1] != 0);
            say(error, error.empty() ? 0 : TalError_Failed);
            if (error.empty() && request.Args[1] != 0)
                Server_FilesChanged();
        }
        break;
    case ServerOp_DeleteFile:
        error = Files_Delete(text);
        say(error, error.empty() ? 0 : TalError_Failed);
        Server_FilesChanged();
        break;
    case ServerOp_Screenshot:
        error = Remote_TakeScreenshot(request.Args[0], g_Reply, sizeof(g_Reply), &reply.Size, &reply.Rets[0]);
        reply.Error = 0;
        if (!error.empty())
            say(error, TalError_Failed);
        break;
    case ServerOp_Press:
    {
        const PadInput input = { request.Args[0], (s32)request.Args[1], (s32)request.Args[2], (s32)request.Args[3], (s32)request.Args[4], request.Args[5] < 5000 ? (u32)request.Args[5] : 5000 };
        error = Remote_Press(input);
        say(error, error.empty() ? 0 : TalError_Failed);
        break;
    }
    case ServerOp_RemovePad:
        error = Remote_RemovePad(request.Args[0]);
        say(error, error.empty() ? 0 : TalError_Failed);
        break;
    case ServerOp_CloseGame:
        error = Remote_CloseGame(request.Args[0]);
        say(error, error.empty() ? 0 : TalError_Failed);
        break;
    case ServerOp_ListProcesses:
        reply.Size = Remote_ListProcesses((u64*)g_Reply, 512) * 16;
        if (reply.Size == 0)
            say("Another program keeps the list of processes for itself. Ultrahand does, for as long as it runs", TalError_Failed);
        break;
    case ServerOp_ListPads:
    {
        std::string pads;
        error = Remote_ListPads(&pads);
        say(error.empty() ? pads : error, error.empty() ? 0 : TalError_Failed);
        break;
    }
    case ServerOp_GetName:
    {
        std::string name;
        error = Remote_GetName(request.Args[0], &name);
        say(error.empty() ? name : error, error.empty() ? 0 : TalError_Failed);
        break;
    }
    case ServerOp_ScanStart:
    {
        const ScanRange* ranges = (const ScanRange*)g_Payload;
        const u32 count = request.Size / sizeof(ScanRange);
        error = request.Args[1] != 0 ? Scan_StartUnknown(request.Args[0], request.Args[2] != 0, ranges, count) :
            Scan_Start(request.Args[0], request.Args[2], request.Args[3], request.Args[4], request.Args[5], ranges, count);
        say_scan();
        break;
    }
    case ServerOp_ScanNext:
        error = Scan_Next(request.Args[0], request.Args[1], request.Args[2], request.Args[3] != 0, request.Args[4] != 0);
        say_scan();
        break;
    case ServerOp_ScanWork:
        error = Scan_Work(request.Args[0] < 1000 ? request.Args[0] : 1000);
        say_scan();
        break;
    case ServerOp_ScanGo:
        error = Scan_Go(request.Args[0] != 0);
        say_scan();
        break;
    case ServerOp_ScanCancel:
        Scan_Cancel();
        say_scan();
        break;
    case ServerOp_ScanEnd:
        Scan_End();
        say_scan();
        break;
    case ServerOp_ScanRead:
    {
        u32 count;
        error = Scan_Read((TalMatch*)g_Reply, request.Args[0] < 10000 ? request.Args[0] : 10000, &count);
        say_scan();
        if (error.empty())
            reply.Size = count * sizeof(TalMatch);
        break;
    }
    default:
        if (request.Op < ServerOp_Hello && request.Size <= TalInputSize)
        {
            Command command = { .Op = request.Op, .Input = g_Payload, .InputSize = request.Size, .Output = g_Reply };
            memcpy(command.Args, request.Args, sizeof(command.Args));
            reply.Error = Engine_Run(command);
            reply.Size = reply.Error == 0 ? command.OutputSize : 0;
            memcpy(reply.Rets, command.Rets, sizeof(reply.Rets));
        }
    }
    return Send(socket, &reply, sizeof(reply)) && Send(socket, g_Reply, reply.Size);
}

static void SetState(std::string ServerState::* field, const std::string& text)
{
    mutexLock(&g_Lock);
    g_State.*field = text;
    mutexUnlock(&g_Lock);
}

ServerState Server_GetState()
{
    mutexLock(&g_Lock);
    const ServerState state = g_State;
    mutexUnlock(&g_Lock);
    return state;
}

// it can write into the game, so only for the own network
static bool IsLocal(u32 address)
{
    const u32 a = ntohl(address);
    return a >> 24 == 10 || a >> 24 == 127 || a >> 20 == 0xAC1 || a >> 16 == 0xC0A8 || a >> 16 == 0xA9FE;
}

static void UpdateAddress()
{
    const u32 address = gethostid();
    const u8* a = (const u8*)&address;
    char text[24] = "";
    if (address != 0 && a[0] != 127 && a[3] != 127)
        snprintf(text, sizeof(text), "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
    SetState(&ServerState::Address, text);
}

static int Listen()
{
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0)
        return -1;
    const int on = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(ServerPort);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listener, (const sockaddr*)&address, sizeof(address)) == 0 && listen(listener, 2) == 0)
        return listener;
    const int error = errno;
    close(listener);
    errno = error;
    return -1;
}

static int Accept(int listener)
{
    sockaddr_in from = {};
    socklen_t size = sizeof(from);
    const int client = accept(listener, (sockaddr*)&from, &size);
    if (client < 0)
        return -1;
    if (!IsLocal(from.sin_addr.s_addr))
    {
        close(client);
        return -1;
    }
    const int on = 1;
    const timeval wait = { 5, 0 };
    setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait));
    const u8* a = (const u8*)&from.sin_addr.s_addr;
    char text[24];
    snprintf(text, sizeof(text), "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
    SetState(&ServerState::Client, text);
    return client;
}

// until the network breaks, like after sleep
static void Serve(int listener)
{
    int client = -1;
    const auto drop = [&]
    {
        if (client >= 0)
            close(client);
        client = -1;
        SetState(&ServerState::Client, "");
    };
    while (true)
    {
        UpdateAddress();
        pollfd waits[] = { { listener, POLLIN, 0 }, { client, POLLIN, 0 } };
        const int ready = poll(waits, client >= 0 ? 2 : 1, 1000);
        if (ready < 0 && errno != EINTR)
            break;
        if (ready <= 0)
            continue;
        if ((waits[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
            break;
        if ((waits[0].revents & POLLIN) != 0)
        {
            drop();
            client = Accept(listener);
            continue;
        }
        if (client < 0 || waits[1].revents == 0)
            continue;
        Request request;
        if (!Receive(client, &request, sizeof(request)) || request.Magic != FrameMagic || request.Size > MaxPayload || !Receive(client, g_Payload, request.Size) || !Answer(client, request))
            drop();
    }
    drop();
}

static void ServerThread(void*)
{
    bool has_sockets = false;
    while (true)
    {
        char text[64];
        if (!has_sockets)
        {
            Result rc = 0;
            for (const u32 size : { 0x40000u, 0x10000u })
            {
                SocketInitConfig config = {};
                config.tcp_tx_buf_size = config.tcp_rx_buf_size = 0x10000;
                config.tcp_tx_buf_max_size = config.tcp_rx_buf_max_size = size;
                config.sb_efficiency = 2;
                config.num_bsd_sessions = 3; // the downloads need one too
                config.bsd_service_type = BsdServiceType_Auto;
                rc = socketInitialize(&config);
                if (R_SUCCEEDED(rc))
                    break;
            }
            has_sockets = R_SUCCEEDED(rc);
            snprintf(text, sizeof(text), "Can't use the network: 0x%x", rc);
        }
        const int listener = has_sockets ? Listen() : -1;
        if (has_sockets && listener < 0)
            snprintf(text, sizeof(text), "Can't use port %d: %d", ServerPort, errno);
        if (listener >= 0)
        {
            SetState(&ServerState::Error, "");
            Serve(listener);
            close(listener);
            socketExit();
            has_sockets = false;
        }
        else
        {
            if (Server_GetState().Error != text)
                Overlay_Log("%s", text);
            SetState(&ServerState::Error, text);
        }
        svcSleepThread(2000000000);
    }
}

Result Server_Start()
{
    static Thread thread;
    const Result rc = threadCreate(&thread, ServerThread, nullptr, nullptr, 0x10000, 0x2C, -2);
    return R_SUCCEEDED(rc) ? threadStart(&thread) : rc;
}
