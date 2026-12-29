#pragma once

#include "feyrn/core/Target.hpp"
#include "feyrn/core/FarArchive.hpp"
#include "feyrn/ir/Bytecode.hpp"
#include "feyrn/vm/Heap.hpp"
#include "feyrn/vm/StringFrame.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace feyrn::vm {

struct VmSandboxPolicy {
    bool allowExternCalls = true;
    bool allowProcessExec = true;
    bool allowFileWrite = true;
    bool allowNetwork = true;
    bool allowRawPtr = true;
    bool allowPluginLoad = true;
    uint64_t maxInstructions = 0; // 0 = unlimited
    size_t maxHeapBytes = 0;      // 0 = unlimited
    uint32_t timeoutMs = 0;       // 0 = unlimited

    static VmSandboxPolicy strictProps() noexcept {
        VmSandboxPolicy p;
        p.allowExternCalls = false;
        p.allowProcessExec = false;
        p.allowFileWrite = false;
        p.allowNetwork = false;
        p.allowRawPtr = false;
        p.allowPluginLoad = false;
        p.maxInstructions = 5'000'000ull;
        p.maxHeapBytes = 32ull * 1024ull * 1024ull;
        p.timeoutMs = 3000u;
        return p;
    }

    static VmSandboxPolicy strictMarkProcessor() noexcept {
        VmSandboxPolicy p;
        p.allowExternCalls = false;
        p.allowProcessExec = false;
        p.allowFileWrite = false;
        p.allowNetwork = false;
        p.allowRawPtr = false;
        p.allowPluginLoad = false;
        p.maxInstructions = 10'000'000ull;
        p.maxHeapBytes = 64ull * 1024ull * 1024ull;
        p.timeoutMs = 5000u;
        return p;
    }
};

struct VmConfig {
    bool debugTrace = false;
    bool skipValidation = false;
    std::ostream* traceOut = nullptr;
    std::ostream* stdoutStream = nullptr;
    std::istream* stdinStream = nullptr;
    std::vector<std::string> programArgs{};
    size_t initialGcThreshold = 64;
    core::TargetSpec target = core::TargetSpec::host();
    VmSandboxPolicy sandbox{};
    std::function<void(VmHeap&, const ir::BytecodeModule&, uint64_t* regs)> initRegs{};
};

struct VmResult {
    bool ok = true;
    std::string error{};
    std::string hint{};
    std::vector<uint64_t> returnSlots{};
    std::vector<std::string> output{};
    std::vector<std::string> stackTrace{};
    size_t liveOwnedAfterRun = 0;
    size_t liveGcAfterRun = 0;
    size_t totalOwnedAllocs = 0;
    size_t totalGcAllocs = 0;
    size_t totalArenaAllocs = 0;
    size_t arenaChunksAllocated = 0;
    size_t arenaChunkReuses = 0;
    size_t slabAllocs = 0;
    size_t gcCycles = 0;
    size_t gcObjectsCollected = 0;
    uint64_t instructionsExecuted = 0;
};

class VirtualMachine {
public:
    static constexpr size_t kStackSlots = 65536;
    static constexpr size_t kWorkerStackSlots = 16384;
    static constexpr size_t kMaxCallDepth = 1024;

    using HostCallHandler = std::function<bool(uint16_t hostId, uint64_t* baseRegs, VmHeap& heap, std::string& outError)>;

    VirtualMachine();
    ~VirtualMachine();

    VirtualMachine(const VirtualMachine&) = delete;
    VirtualMachine& operator=(const VirtualMachine&) = delete;

    void setHostHandler(HostCallHandler handler) noexcept {
        hostHandler_ = std::move(handler);
    }
    HostCallHandler takeHostHandler() noexcept {
        return std::exchange(hostHandler_, HostCallHandler{});
    }

    const std::vector<uint64_t>& globals() const noexcept { return globals_; }

    VmResult execute(const ir::BytecodeModule& module,
                     std::string_view entryFunc,
                     const VmConfig& config = {});

    static bool validateModule(const ir::BytecodeModule& module, std::string& outError);

    struct ConcurrencyRuntime;

private:
    struct CallFrame {
        const ir::FunctionChunk* fn = nullptr;
        uint16_t fnIdx = 0;
        uint32_t base = 0;
        size_t ip = 0;
        size_t arenaBaseDepth = 0;
        ObjectHeader* activeSelfProxy = nullptr;
    };

    struct ExecContext {
        std::vector<uint64_t> stack{};
        std::array<CallFrame, kMaxCallDepth> frames{};
        size_t frameCount = 0;
        VmHeap::ArenaState arena{};
        ObjectHeader* activeException = nullptr;
        bool isWorker = false;
        bool runningInit = false;
        size_t bootstrapNext = 0;
        const ir::FunctionChunk* entryFn = nullptr;
        bool ok = true;
        std::string error{};
        std::string errorHint{};
        std::vector<uint64_t> returnSlots{};
        std::vector<std::string> stackTrace{};
        std::string throwFnName{};
        uint32_t throwLine = 0;
        uint64_t opCount = 0;
        ObjectHeader* thrownExceptionObj = nullptr;
    };

    template <bool DebugTrace>
    VmResult executeImpl(const ir::BytecodeModule& module,
                         std::string_view entryFunc,
                         const VmConfig& config);

    template <bool DebugTrace>
    bool runLoop(ir::BytecodeModule& module,
                 ExecContext& ctx,
                 const VmConfig* config,
                 std::vector<std::string>* outOutput);

    void scanGcRoots(const ir::BytecodeModule& module,
                     const ExecContext& ctx,
                     const std::function<void(ObjectHeader*)>& markRoot) noexcept;
    const ir::ReflectTypeEntry* resolveReflectType(const ir::BytecodeModule& module, uint64_t handle) const noexcept;
    const ir::ReflectFieldEntry* resolveReflectField(const ir::BytecodeModule& module, uint64_t handle) const noexcept;
    const ir::ReflectMethodEntry* resolveReflectMethod(const ir::BytecodeModule& module, uint64_t handle) const noexcept;
    const ir::ReflectParamEntry* resolveReflectParam(const ir::BytecodeModule& module, uint64_t handle) const noexcept;
    const std::vector<ir::ReflectMarkEntry>* resolveTargetMarks(const ir::BytecodeModule& module, uint64_t handle) const noexcept;
    uint64_t materializeMarkObject(const ir::BytecodeModule& module, const ir::ReflectMarkEntry& rme);
    void setupBootstrapFrame(const ir::BytecodeModule& module, ExecContext& ctx, size_t bootIdx);
    bool linkDynamicModule(ir::BytecodeModule& host,
                           const ir::BytecodeModule& plugin,
                           std::vector<std::string>& outLoadedClasses,
                           std::string& outError);
    bool handleRuntimeHostCall(ir::BytecodeModule& module,
                               ExecContext& ctx,
                               uint16_t hostId,
                               uint64_t* baseRegs,
                               std::string& outError,
                               ObjectHeader** outException = nullptr,
                               size_t remainingStackSlots = kStackSlots);

    struct ArgBox {
        enum class Kind : uint8_t { Null, Int, Double, Bool, String, Object, ClassHandle };
        Kind kind = Kind::Null;
        uint64_t raw = 0;
        std::string strVal{};
        uint32_t typeIdx = 0;
        int32_t argIndex = -1;
        uint32_t reflectParamIdx = 0xFFFFFFFFu;
    };

    struct MethodCallBox {
        ObjectHeader* proxyObj = nullptr;
        ObjectHeader* targetObj = nullptr;
        uint32_t reflectMethodIdx = 0;
        uint16_t vslot = 0xFFFFu;
        uint16_t targetFnIdx = 0xFFFFu;
        bool selfIntercept = false;
        std::vector<ObjectHeader*> argObjs{};
    };

    struct PrototypeEntry {
        ObjectHeader* handlerObj = nullptr;
        ObjectHeader* targetObj = nullptr;
        uint32_t targetTypeIdx = 0; // 1-based reflectTypes index
        uint16_t invokeFnIdx = 0xFFFFu;
        bool selfIntercept = false;
    };

    ObjectHeader* allocArgBox(const ir::BytecodeModule& module, ArgBox box);
    bool invokeTargetMethodWithArgs(ir::BytecodeModule& module,
                                    ObjectHeader* proxyObj,
                                    ObjectHeader* targetObj,
                                    const ir::ReflectMethodEntry& rm,
                                    uint16_t targetFnIdx,
                                    bool selfIntercept,
                                    const std::vector<ObjectHeader*>& argObjs,
                                    ObjectHeader*& outArgObj,
                                    std::string& outError,
                                    ObjectHeader** outException = nullptr);
    bool dispatchPrototypeCall(ir::BytecodeModule& module,
                               ObjectHeader* proxyObj,
                               uint32_t reflectMethodIdx,
                               uint16_t vslot,
                               const uint64_t* rawArgRegs,
                               uint64_t* outRetRegs,
                               std::string& outError,
                               ObjectHeader** outException = nullptr);
    void runObjectDestroyWrapper(ir::BytecodeModule& module, ObjectHeader* obj, uint16_t destroyFnIdx);
    uint16_t resolvePrototypeInvokeFn(const ir::BytecodeModule& module, ObjectHeader* handlerObj) const noexcept;
    const ir::ReflectMethodEntry* findReflectMethodForVslot(const ir::BytecodeModule& module,
                                                            uint32_t targetTypeIdx1Based,
                                                            uint16_t vslot,
                                                            uint32_t* outIdx = nullptr) const noexcept;

    ExecContext mainCtx_{};
    std::vector<uint64_t> globals_;
    VmHeap heap_;
    HostCallHandler hostHandler_{};
    std::vector<ir::ReflectTypeEntry> dynReflectTypes_{};
    mutable std::recursive_mutex protoMutex_{};
    std::unordered_map<ObjectHeader*, PrototypeEntry> prototypeHandlers_{};
    std::unordered_map<ObjectHeader*, ArgBox> argBoxes_{};
    std::unordered_map<ObjectHeader*, MethodCallBox> methodCallBoxes_{};
    std::unique_ptr<ConcurrencyRuntime> rt_{};
    std::unordered_map<std::string, void*> dlHandles_{};
    std::unordered_map<int64_t, core::FarArchive> farHandles_{};
    int64_t nextFarHandle_ = 1;
    std::vector<std::string>* activeOutput_ = nullptr;
    const VmConfig* activeConfig_ = nullptr;
    std::istream* activeInput_ = nullptr;
    std::mutex outputMutex_{};
    mutable std::mutex activeCtxMutex_{};
    std::vector<const ExecContext*> activeCtxs_{};
};

}
