#include "feyrn/core/Parallel.hpp"
#include "feyrn/sema/FlowAnalyzer.hpp"

#include <algorithm>
#include <charconv>
#include <unordered_map>
#include <unordered_set>

namespace feyrn::sema {

namespace {

using frontend::TokenKind;

int64_t satAdd(int64_t a, int64_t b) noexcept {
    __int128 r = static_cast<__int128>(a) + static_cast<__int128>(b);
    if (r > IntInterval::kMax) return IntInterval::kMax;
    if (r < IntInterval::kMin) return IntInterval::kMin;
    return static_cast<int64_t>(r);
}

int64_t satSub(int64_t a, int64_t b) noexcept {
    __int128 r = static_cast<__int128>(a) - static_cast<__int128>(b);
    if (r > IntInterval::kMax) return IntInterval::kMax;
    if (r < IntInterval::kMin) return IntInterval::kMin;
    return static_cast<int64_t>(r);
}

int64_t satMul(int64_t a, int64_t b) noexcept {
    __int128 r = static_cast<__int128>(a) * static_cast<__int128>(b);
    if (r > IntInterval::kMax) return IntInterval::kMax;
    if (r < IntInterval::kMin) return IntInterval::kMin;
    return static_cast<int64_t>(r);
}

TokenKind flipRelOp(TokenKind op) noexcept {
    switch (op) {
        case TokenKind::Less:         return TokenKind::Greater;
        case TokenKind::LessEq:    return TokenKind::GreaterEq;
        case TokenKind::Greater:      return TokenKind::Less;
        case TokenKind::GreaterEq: return TokenKind::LessEq;
        default:                      return op;
    }
}

TokenKind negateRelOp(TokenKind op) noexcept {
    switch (op) {
        case TokenKind::Less:         return TokenKind::GreaterEq;
        case TokenKind::LessEq:    return TokenKind::Greater;
        case TokenKind::Greater:      return TokenKind::LessEq;
        case TokenKind::GreaterEq: return TokenKind::Less;
        case TokenKind::EqEq:   return TokenKind::BangEq;
        case TokenKind::BangEq:    return TokenKind::EqEq;
        default:                      return op;
    }
}

bool isRelOp(TokenKind op) noexcept {
    return op == TokenKind::Less || op == TokenKind::LessEq ||
           op == TokenKind::Greater || op == TokenKind::GreaterEq ||
           op == TokenKind::EqEq || op == TokenKind::BangEq;
}

const frontend::Expr* unwrapGroup(const frontend::Expr* e) noexcept {
    while (e) {
        if (const auto* g = std::get_if<frontend::GroupingExpr>(&e->node)) {
            e = g->inner.get();
        } else {
            break;
        }
    }
    return e;
}

std::optional<int64_t> parseIntLiteral(std::string_view sv) noexcept {
    std::string clean;
    clean.reserve(sv.size());
    for (char c : sv) {
        if (c == '_' || c == 'L' || c == 'l') continue;
        clean.push_back(c);
    }
    if (clean.empty()) return std::nullopt;
    int64_t v = 0;
    const auto [ptr, ec] = std::from_chars(clean.data(), clean.data() + clean.size(), v);
    if (ec == std::errc{} && ptr == clean.data() + clean.size()) return v;
    return std::nullopt;
}

bool isNullLit(const frontend::Expr* e) noexcept {
    e = unwrapGroup(e);
    if (!e) return false;
    if (const auto* lit = std::get_if<frontend::LiteralExpr>(&e->node)) {
        return lit->kind == TokenKind::KwNull;
    }
    return false;
}

bool isBoolLit(const frontend::Expr* e, bool& out) noexcept {
    e = unwrapGroup(e);
    if (!e) return false;
    if (const auto* lit = std::get_if<frontend::LiteralExpr>(&e->node)) {
        if (lit->kind == TokenKind::KwTrue)  { out = true; return true; }
        if (lit->kind == TokenKind::KwFalse) { out = false; return true; }
    }
    return false;
}

NullState joinNull(NullState a, NullState b) noexcept {
    if (a == NullState::Bottom) return b;
    if (b == NullState::Bottom) return a;
    if (a == b) return a;
    return NullState::MaybeNull;
}

TriBool joinBool(TriBool a, TriBool b) noexcept {
    return (a == b) ? a : TriBool::Unknown;
}

struct VarState {
    IntInterval interval = IntInterval::top();
    NullState nullState = NullState::MaybeNull;
    TriBool boolVal = TriBool::Unknown;
    std::optional<int64_t> knownArrayLen{};

    bool isContradictory() const noexcept {
        return interval.isEmpty() || nullState == NullState::Bottom;
    }

    static VarState join(const VarState& a, const VarState& b) noexcept {
        VarState r;
        r.interval = IntInterval::join(a.interval, b.interval);
        r.nullState = joinNull(a.nullState, b.nullState);
        r.boolVal = joinBool(a.boolVal, b.boolVal);
        if (a.knownArrayLen && b.knownArrayLen && *a.knownArrayLen == *b.knownArrayLen) {
            r.knownArrayLen = a.knownArrayLen;
        }
        return r;
    }
};

struct AbstractEnv {
    bool reachable = true;
    std::unordered_map<std::string_view, VarState> vars;

    const VarState* lookup(std::string_view name) const noexcept {
        auto it = vars.find(name);
        return it == vars.end() ? nullptr : &it->second;
    }

    VarState& getOrCreate(std::string_view name) {
        return vars[name];
    }

    bool hasContradiction() const noexcept {
        for (const auto& [_, st] : vars) {
            if (st.isContradictory()) return true;
        }
        return false;
    }

    static AbstractEnv join(const AbstractEnv& a, const AbstractEnv& b) {
        if (!a.reachable) return b;
        if (!b.reachable) return a;
        AbstractEnv out;
        out.reachable = true;
        for (const auto& [name, sta] : a.vars) {
            if (const VarState* stb = b.lookup(name)) {
                out.vars[name] = VarState::join(sta, *stb);
            }
        }
        return out;
    }
};

void collectMutatedVarsInStmt(const frontend::Stmt* stmt, std::unordered_set<std::string_view>& out);

void collectMutatedVarsInExpr(const frontend::Expr* expr, std::unordered_set<std::string_view>& out) {
    if (!expr) return;
    std::visit([&](const auto& node) {
        using T = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<T, frontend::BinaryExpr>) {
            const bool isAssign = node.op == TokenKind::Assign ||
                                  node.op == TokenKind::PlusEq ||
                                  node.op == TokenKind::MinusEq ||
                                  node.op == TokenKind::StarEq ||
                                  node.op == TokenKind::SlashEq ||
                                  node.op == TokenKind::PercentEq;
            if (isAssign && node.left) {
                if (const auto* id = std::get_if<frontend::IdentExpr>(&unwrapGroup(node.left.get())->node)) {
                    out.insert(id->name);
                }
            }
            collectMutatedVarsInExpr(node.left.get(), out);
            collectMutatedVarsInExpr(node.right.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::UnaryExpr>) {
            if (node.op == TokenKind::PlusPlus || node.op == TokenKind::MinusMinus) {
                if (const auto* id = std::get_if<frontend::IdentExpr>(&unwrapGroup(node.operand.get())->node)) {
                    out.insert(id->name);
                }
            }
            collectMutatedVarsInExpr(node.operand.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::GroupingExpr>) {
            collectMutatedVarsInExpr(node.inner.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::CallExpr>) {
            collectMutatedVarsInExpr(node.callee.get(), out);
            for (const auto& a : node.args) collectMutatedVarsInExpr(a.value.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::MemberExpr>) {
            collectMutatedVarsInExpr(node.object.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::IndexExpr>) {
            collectMutatedVarsInExpr(node.object.get(), out);
            collectMutatedVarsInExpr(node.index.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::TernaryExpr>) {
            collectMutatedVarsInExpr(node.condition.get(), out);
            collectMutatedVarsInExpr(node.thenExpr.get(), out);
            collectMutatedVarsInExpr(node.elseExpr.get(), out);
        }
    }, expr->node);
}

void collectMutatedVarsInStmt(const frontend::Stmt* stmt, std::unordered_set<std::string_view>& out) {
    if (!stmt) return;
    std::visit([&](const auto& node) {
        using T = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<T, frontend::BlockStmt>) {
            for (const auto& s : node.statements) collectMutatedVarsInStmt(s.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::ExprStmt>) {
            collectMutatedVarsInExpr(node.expr.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::VarDeclStmt>) {
            collectMutatedVarsInExpr(node.initializer.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::IfStmt>) {
            for (const auto& br : node.branches) {
                collectMutatedVarsInExpr(br.condition.get(), out);
                collectMutatedVarsInStmt(br.body.get(), out);
            }
            collectMutatedVarsInStmt(node.elseBranch.get(), out);
            collectMutatedVarsInStmt(node.afterBranch.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::WhileStmt>) {
            collectMutatedVarsInExpr(node.condition.get(), out);
            collectMutatedVarsInStmt(node.body.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::DoWhileStmt>) {
            collectMutatedVarsInStmt(node.body.get(), out);
            collectMutatedVarsInExpr(node.condition.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::ForInStmt>) {
            out.insert(node.varName);
            collectMutatedVarsInStmt(node.body.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::ForCStmt>) {
            collectMutatedVarsInStmt(node.init.get(), out);
            collectMutatedVarsInExpr(node.step.get(), out);
            collectMutatedVarsInStmt(node.body.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::TryStmt>) {
            collectMutatedVarsInStmt(node.body.get(), out);
            for (const auto& c : node.catches) collectMutatedVarsInStmt(c.body.get(), out);
            collectMutatedVarsInStmt(node.elseBranch.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::ArenaStmt>) {
            collectMutatedVarsInStmt(node.body.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::ProvideStmt>) {
            collectMutatedVarsInStmt(node.body.get(), out);
        } else if constexpr (std::is_same_v<T, frontend::WhenStmt>) {
            for (const auto& br : node.branches) {
                collectMutatedVarsInStmt(br.body.get(), out);
                collectMutatedVarsInExpr(br.exprBody.get(), out);
            }
        }
    }, stmt->node);
}

bool isThrowExpr(const frontend::Expr* expr) noexcept {
    expr = unwrapGroup(expr);
    if (!expr) return false;
    if (const auto* mem = std::get_if<frontend::MemberExpr>(&expr->node)) {
        return mem->member == "throw";
    }
    return false;
}

bool stmtIsSingleThrow(const frontend::Stmt* stmt) noexcept {
    if (!stmt) return false;
    if (const auto* blk = std::get_if<frontend::BlockStmt>(&stmt->node)) {
        if (blk->statements.empty()) return false;
        return stmtIsSingleThrow(blk->statements.back().get());
    }
    if (const auto* es = std::get_if<frontend::ExprStmt>(&stmt->node)) {
        return isThrowExpr(es->expr.get());
    }
    return false;
}

std::string_view receiverIdentOfCall(const frontend::Stmt* stmt) noexcept {
    if (!stmt) return {};
    const auto* es = std::get_if<frontend::ExprStmt>(&stmt->node);
    if (!es || !es->expr) return {};
    const frontend::Expr* e = unwrapGroup(es->expr.get());
    if (const auto* call = std::get_if<frontend::CallExpr>(&e->node)) {
        e = unwrapGroup(call->callee.get());
    }
    if (const auto* mem = std::get_if<frontend::MemberExpr>(&e->node)) {
        if (mem->isNullSafe || !mem->object) return {};
        if (const auto* id = std::get_if<frontend::IdentExpr>(&unwrapGroup(mem->object.get())->node)) {
            return id->name;
        }
    }
    return {};
}

std::string_view testedVarInCond(const frontend::Expr* cond) noexcept {
    cond = unwrapGroup(cond);
    if (!cond) return {};
    if (const auto* bin = std::get_if<frontend::BinaryExpr>(&cond->node)) {
        if (bin->op == TokenKind::EqEq) {
            if (const auto* id = std::get_if<frontend::IdentExpr>(&unwrapGroup(bin->left.get())->node)) {
                return id->name;
            }
            if (const auto* id = std::get_if<frontend::IdentExpr>(&unwrapGroup(bin->right.get())->node)) {
                return id->name;
            }
        }
    }
    if (const auto* c = std::get_if<frontend::CastExpr>(&cond->node); c && c->expr) {
        if (const auto* id = std::get_if<frontend::IdentExpr>(&unwrapGroup(c->expr.get())->node)) {
            return id->name;
        }
    }
    return {};
}

struct TupleSlotPat {
    enum class Kind : uint8_t { Unknown, Wildcard, IntRange, ExactStr, ExactBool, TypePat };
    Kind kind = Kind::Unknown;
    int64_t lo = 0;
    int64_t hi = 0;
    std::string_view strVal{};
    bool boolVal = false;
    TypeID typeId = kErrorType;
};

bool isSubtypeHelper(const SemaContext& ctx, TypeID sub, TypeID sup) noexcept {
    if (sub == sup) return true;
    const std::string* subFqn = nullptr;
    auto it = ctx.typeIdToFqn.find(sub);
    if (it == ctx.typeIdToFqn.end()) return false;
    subFqn = &it->second;
    auto cit = ctx.classes.find(*subFqn);
    if (cit == ctx.classes.end()) return false;
    std::unordered_set<TypeID> visited;
    std::vector<const ClassSymbol*> stack;
    stack.push_back(&cit->second);
    while (!stack.empty()) {
        const ClassSymbol* cur = stack.back();
        stack.pop_back();
        if (!cur || !visited.insert(cur->typeId).second) continue;
        if (cur->typeId == sup) return true;
        for (TypeID b : cur->bases) {
            auto bit = ctx.typeIdToFqn.find(b);
            if (bit != ctx.typeIdToFqn.end()) {
                if (auto bcit = ctx.classes.find(bit->second); bcit != ctx.classes.end()) {
                    stack.push_back(&bcit->second);
                }
            }
        }
    }
    return false;
}

bool slotSubsumes(const SemaContext& ctx, const TupleSlotPat& prev, const TupleSlotPat& cur) noexcept {
    if (prev.kind == TupleSlotPat::Kind::Wildcard) return true;
    if (prev.kind == TupleSlotPat::Kind::Unknown || cur.kind == TupleSlotPat::Kind::Unknown) return false;
    if (prev.kind != cur.kind) return false;
    switch (prev.kind) {
        case TupleSlotPat::Kind::IntRange:  return prev.lo <= cur.lo && cur.hi <= prev.hi;
        case TupleSlotPat::Kind::ExactStr:  return prev.strVal == cur.strVal;
        case TupleSlotPat::Kind::ExactBool: return prev.boolVal == cur.boolVal;
        case TupleSlotPat::Kind::TypePat:
            return prev.typeId != kErrorType && cur.typeId != kErrorType &&
                   isSubtypeHelper(ctx, cur.typeId, prev.typeId);
        default: return false;
    }
}

bool tupleSubsumes(const SemaContext& ctx,
                   const std::vector<TupleSlotPat>& prev,
                   const std::vector<TupleSlotPat>& cur) noexcept {
    if (prev.size() != cur.size()) return false;
    for (size_t i = 0; i < prev.size(); ++i) {
        if (!slotSubsumes(ctx, prev[i], cur[i])) return false;
    }
    return true;
}

class MethodFlowRunner {
public:
    struct ParamPrecondition {
        size_t paramIdx = 0;
        std::string paramName{};
        TokenKind op = TokenKind::EqEq;
        int64_t rhsVal = 0;
        bool isNullCheck = false;
        bool requireNonNull = false;
        std::string text{};
    };

    explicit MethodFlowRunner(SemaContext& ctx) : ctx_(ctx) {}

    void registerPreconditions(const frontend::ClassDecl& cls) {
        for (const auto& m : cls.methods) {
            if (m.requireExprs.empty() || m.params.empty()) continue;
            std::vector<ParamPrecondition> pcs;
            for (const auto& req : m.requireExprs) {
                const frontend::Expr* e = unwrapGroup(req.get());
                if (!e) continue;
                const auto* bin = std::get_if<frontend::BinaryExpr>(&e->node);
                if (!bin) continue;
                const auto* lhsId = std::get_if<frontend::IdentExpr>(&unwrapGroup(bin->left.get())->node);
                if (!lhsId) continue;
                size_t pIdx = m.params.size();
                for (size_t i = 0; i < m.params.size(); ++i) {
                    if (m.params[i].name == lhsId->name) { pIdx = i; break; }
                }
                if (pIdx >= m.params.size()) continue;
                if (isNullLit(bin->right.get()) && bin->op == TokenKind::BangEq) {
                    pcs.push_back(ParamPrecondition{
                        .paramIdx = pIdx,
                        .paramName = std::string(lhsId->name),
                        .op = TokenKind::BangEq,
                        .rhsVal = 0,
                        .isNullCheck = true,
                        .requireNonNull = true,
                        .text = std::string(lhsId->name) + " != null"
                    });
                    continue;
                }
                int64_t rv = 0;
                if (evalConstInt(bin->right.get(), rv)) {
                    std::string_view opStr = "==";
                    switch (bin->op) {
                        case TokenKind::Greater:   opStr = ">"; break;
                        case TokenKind::GreaterEq: opStr = ">="; break;
                        case TokenKind::Less:      opStr = "<"; break;
                        case TokenKind::LessEq:    opStr = "<="; break;
                        case TokenKind::EqEq:      opStr = "=="; break;
                        case TokenKind::BangEq:    opStr = "!="; break;
                        default: continue;
                    }
                    pcs.push_back(ParamPrecondition{
                        .paramIdx = pIdx,
                        .paramName = std::string(lhsId->name),
                        .op = bin->op,
                        .rhsVal = rv,
                        .isNullCheck = false,
                        .requireNonNull = false,
                        .text = std::string(lhsId->name) + " " + std::string(opStr) + " " + std::to_string(rv)
                    });
                }
            }
            if (!pcs.empty()) {
                const std::string fqKey = std::string(cls.name) + "::" + std::string(m.name);
                methodPreconds_[fqKey] = pcs;
                const std::string shortKey(m.name);
                if (methodPrecondsShortCount_[shortKey] == 0) {
                    methodPreconds_[shortKey] = pcs;
                } else {
                    methodPreconds_.erase(shortKey);
                }
                methodPrecondsShortCount_[shortKey]++;
            }
        }
    }

    void runMethod(const frontend::ClassDecl& cls, const frontend::MethodDecl& method) {
        if (!method.body || method.isExtern || method.isEmbody) return;
        loopDepth_ = 0;
        returnCleanups_.clear();
        currentClassName_ = cls.name;
        currentMethodName_ = method.name;
        currentIsPure_ = false;
        currentHasEffects_ = false;
        currentAllowedEffectMask_ = 0;
        if (auto cit = ctx_.classes.find(cls.name); cit != ctx_.classes.end()) {
            for (const auto& mSym : cit->second.methods) {
                if (mSym.decl == &method) {
                    currentIsPure_ = mSym.isPure;
                    currentHasEffects_ = mSym.hasEffects;
                    currentAllowedEffectMask_ = mSym.allowedEffectMask;
                    break;
                }
            }
        }
        AbstractEnv env;
        std::unordered_set<std::string_view> paramNames;
        // Initialize parameters with top interval & MaybeNull (unknown input domain).
        for (const auto& p : method.params) {
            paramNames.insert(p.name);
            VarState st;
            st.interval = IntInterval::top();
            st.nullState = NullState::MaybeNull;
            env.vars[p.name] = st;
        }
        std::unordered_set<std::string_view> classManageFields;
        for (const auto& f : cls.fields) {
            if (f.isClassManage) classManageFields.insert(f.name);
        }
        currentClassManageFields_ = classManageFields;

        auto exprValidForRequire = [&](auto&& self, const frontend::Expr* e) -> bool {
            e = unwrapGroup(e);
            if (!e) return false;
            return std::visit([&](const auto& node) -> bool {
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, frontend::LiteralExpr>) {
                    return true;
                } else if constexpr (std::is_same_v<T, frontend::IdentExpr>) {
                    if (node.name == "this") return false;
                    if (paramNames.contains(node.name) || classManageFields.contains(node.name)) return true;
                    return !node.name.empty() && std::isupper(static_cast<unsigned char>(node.name[0]));
                } else if constexpr (std::is_same_v<T, frontend::UnaryExpr>) {
                    return self(self, node.operand.get());
                } else if constexpr (std::is_same_v<T, frontend::BinaryExpr>) {
                    return self(self, node.left.get()) && self(self, node.right.get());
                } else if constexpr (std::is_same_v<T, frontend::MemberExpr>) {
                    return self(self, node.object.get());
                } else if constexpr (std::is_same_v<T, frontend::GroupingExpr>) {
                    return self(self, node.inner.get());
                } else {
                    return false;
                }
            }, e->node);
        };

        // Idiom hint: leading throw-guard -> `require` (only when condition uses params, constants, or class-manage)
        if (!method.isConstructor && !method.isDestructor) {
            if (const auto* blk = std::get_if<frontend::BlockStmt>(&method.body->node);
                blk && !blk->statements.empty()) {
                if (const auto* ifs = std::get_if<frontend::IfStmt>(&blk->statements[0]->node);
                    ifs && ifs->branches.size() == 1 && !ifs->elseBranch &&
                    stmtIsSingleThrow(ifs->branches[0].body.get()) &&
                    exprValidForRequire(exprValidForRequire, ifs->branches[0].condition.get())) {
                    warn(ifs->branches[0].span,
                         "Consider replacing leading throw-guard with 'require <negated-condition>;'");
                }
            }
        }

        analyzeStmt(*method.body, env);
        checkManualBranchLeaks(*method.body);

        // Defer return analysis: >= 2 return statements preceded by identical cleanup
        if (returnCleanups_.size() >= 2) {
            std::unordered_map<std::string, std::vector<core::Span>> byFp;
            for (const auto& rc : returnCleanups_) {
                byFp[rc.first].push_back(rc.second);
            }
            for (const auto& [fp, spans] : byFp) {
                if (spans.size() >= 2) {
                    warn(spans.front(),
                         "Duplicated cleanup before multiple 'return' statements; consider using 'defer return { ... }'");
                }
            }
        }
    }

    void setDiagSink(std::vector<SemaDiagnostic>* sink) noexcept { diagSink_ = sink; }
    void copyPreconditionsFrom(const MethodFlowRunner& other) {
        methodPreconds_ = other.methodPreconds_;
        methodPrecondsShortCount_ = other.methodPrecondsShortCount_;
    }

private:
    SemaContext& ctx_;
    std::vector<SemaDiagnostic>* diagSink_ = nullptr;
    int loopDepth_ = 0;
    std::vector<std::pair<std::string, core::Span>> returnCleanups_;
    std::unordered_set<uint64_t> warnedConcatKeys_;
    std::unordered_map<std::string, std::vector<ParamPrecondition>> methodPreconds_;
    std::unordered_map<std::string, int> methodPrecondsShortCount_;
    std::string_view currentClassName_{};
    std::string_view currentMethodName_{};
    bool currentIsPure_ = false;
    bool currentHasEffects_ = false;
    uint8_t currentAllowedEffectMask_ = 0;
    std::unordered_set<std::string_view> currentClassManageFields_;

    void error(core::Span span, std::string msg) {
        auto& sink = diagSink_ ? *diagSink_ : ctx_.diagnostics;
        sink.push_back(SemaDiagnostic{
            .message = std::move(msg),
            .span = span,
            .isWarning = false
        });
    }

    static bool evalConstInt(const frontend::Expr* e, int64_t& out) noexcept {
        e = unwrapGroup(e);
        if (!e) return false;
        if (const auto* lit = std::get_if<frontend::LiteralExpr>(&e->node)) {
            if (auto pv = parseIntLiteral(lit->value)) {
                out = *pv;
                return true;
            }
        } else if (const auto* un = std::get_if<frontend::UnaryExpr>(&e->node)) {
            if (un->op == TokenKind::Minus) {
                int64_t inner = 0;
                if (evalConstInt(un->operand.get(), inner)) {
                    out = (inner == std::numeric_limits<int64_t>::min()) ? inner : -inner;
                    return true;
                }
            }
        }
        return false;
    }

    static uint8_t effectBit(std::string_view eff) noexcept {
        if (eff == "IO")     return kEffectIO;
        if (eff == "NET")    return kEffectNET;
        if (eff == "DB")     return kEffectDB;
        if (eff == "THREAD") return kEffectTHREAD;
        if (eff == "NATIVE") return kEffectNATIVE;
        if (eff == "STATE")  return kEffectSTATE;
        return 0;
    }

    static std::string_view classifyCallEffect(std::string_view receiverName) noexcept {
        if (receiverName == "Console" || receiverName == "File" || receiverName == "Scanner" ||
            receiverName == "PrintWriter" || receiverName == "Path" || receiverName == "Dir" ||
            receiverName == "StdIn" || receiverName == "StdOut") {
            return "IO";
        }
        if (receiverName == "HttpClient" || receiverName == "HttpServer" || receiverName == "TcpSocket" ||
            receiverName == "UdpSocket" || receiverName == "WebSocket" || receiverName == "Dns") {
            return "NET";
        }
        if (receiverName == "Database" || receiverName == "Connection" ||
            receiverName == "PreparedStatement" || receiverName == "ResultSet") {
            return "DB";
        }
        if (receiverName == "Thread" || receiverName == "ThreadPool" ||
            receiverName == "Tasks" || receiverName == "Channel" || receiverName == "Mutex") {
            return "THREAD";
        }
        return {};
    }

    void checkCallContractsAndEffects(const frontend::CallExpr& call, core::Span span, const AbstractEnv& env) {
        const frontend::Expr* callee = unwrapGroup(call.callee.get());
        if (!callee) return;
        std::string fqKey;
        std::string shortKey;
        std::string_view receiverName;
        std::string displayTarget;

        if (const auto* mem = std::get_if<frontend::MemberExpr>(&callee->node)) {
            shortKey = std::string(mem->member);
            displayTarget = std::string(mem->member);
            const frontend::Expr* obj = unwrapGroup(mem->object.get());
            if (obj) {
                auto resolveReceiverTypeName = [&](const frontend::Expr* e) -> std::string_view {
                    auto it = ctx_.exprTypes.find(e);
                    if (it == ctx_.exprTypes.end() || it->second == kErrorType) return {};
                    TypeID tid = it->second;
                    for (int depth = 0; depth < 4; ++depth) {
                        const auto& ti = ctx_.types.get(tid);
                        if (ti.kind == TypeKind::Nullable || ti.kind == TypeKind::NonNull || ti.kind == TypeKind::Exact) {
                            tid = ti.inner;
                        } else {
                            break;
                        }
                    }
                    const auto& ti = ctx_.types.get(tid);
                    if (ti.kind == TypeKind::Class || ti.kind == TypeKind::Contract || ti.kind == TypeKind::Enum) {
                        return ti.name;
                    }
                    return {};
                };
                if (const auto* oid = std::get_if<frontend::IdentExpr>(&obj->node)) {
                    const std::string_view tn = resolveReceiverTypeName(obj);
                    receiverName = !tn.empty() ? tn : oid->name;
                    fqKey = std::string(receiverName) + "::" + std::string(mem->member);
                    displayTarget = std::string(oid->name) + "." + std::string(mem->member);
                } else if (const std::string_view tn = resolveReceiverTypeName(obj); !tn.empty()) {
                    receiverName = tn;
                    fqKey = std::string(receiverName) + "::" + std::string(mem->member);
                    displayTarget = std::string(receiverName) + "." + std::string(mem->member);
                }
            }
        } else if (const auto* id = std::get_if<frontend::IdentExpr>(&callee->node)) {
            shortKey = std::string(id->name);
            fqKey = std::string(currentClassName_) + "::" + std::string(id->name);
            displayTarget = std::string(id->name);
        }

        // 1. Static *pure / *effects enforcement
        if ((currentIsPure_ || currentHasEffects_) && !receiverName.empty()) {
            const std::string_view eff = classifyCallEffect(receiverName);
            if (!eff.empty()) {
                if (currentIsPure_) {
                    error(span, "Pure method '" + std::string(currentMethodName_) + "' cannot perform " +
                                std::string(eff) + " effect via '" + displayTarget +
                                "'; remove '*pure' or declare '*effects <- [Effect." + std::string(eff) + "]'");
                } else if ((currentAllowedEffectMask_ & effectBit(eff)) == 0) {
                    error(span, "Method '" + std::string(currentMethodName_) + "' performs undeclared " +
                                std::string(eff) + " effect via '" + displayTarget +
                                "'; add 'Effect." + std::string(eff) + "' to '*effects'");
                }
            }
        }

        // 2. Interprocedural `require` precondition checking
        const std::vector<ParamPrecondition>* pcs = nullptr;
        if (!fqKey.empty()) {
            if (auto it = methodPreconds_.find(fqKey); it != methodPreconds_.end()) pcs = &it->second;
        }
        if (!pcs && !shortKey.empty()) {
            if (auto it = methodPreconds_.find(shortKey); it != methodPreconds_.end()) pcs = &it->second;
        }
        if (!pcs) return;
        for (const auto& pc : *pcs) {
            if (pc.paramIdx >= call.args.size()) continue;
            const frontend::Expr* argExpr = call.args[pc.paramIdx].value.get();
            if (!argExpr) continue;
            if (pc.isNullCheck && pc.requireNonNull) {
                if (isNullLit(argExpr)) {
                    error(argExpr->span, "Precondition violation calling '" + displayTarget +
                                         "': argument '" + pc.paramName + "' is null, violating 'require " +
                                         pc.text + "'");
                } else if (const auto* aid = std::get_if<frontend::IdentExpr>(&unwrapGroup(argExpr)->node)) {
                    if (auto vit = env.vars.find(aid->name); vit != env.vars.end() &&
                        vit->second.nullState == NullState::DefinitelyNull) {
                        error(argExpr->span, "Precondition violation calling '" + displayTarget +
                                             "': argument '" + pc.paramName + "' is null, violating 'require " +
                                             pc.text + "'");
                    }
                }
                continue;
            }
            const IntInterval iv = evalInterval(argExpr, env);
            const bool hasLo = (iv.lo != IntInterval::kMin);
            const bool hasHi = (iv.hi != IntInterval::kMax);
            if (!hasLo && !hasHi) continue;
            bool violated = false;
            switch (pc.op) {
                case TokenKind::Greater:   violated = (hasHi && iv.hi <= pc.rhsVal); break;
                case TokenKind::GreaterEq: violated = (hasHi && iv.hi < pc.rhsVal); break;
                case TokenKind::Less:      violated = (hasLo && iv.lo >= pc.rhsVal); break;
                case TokenKind::LessEq:    violated = (hasLo && iv.lo > pc.rhsVal); break;
                case TokenKind::EqEq:
                    violated = (hasLo && pc.rhsVal < iv.lo) || (hasHi && pc.rhsVal > iv.hi);
                    break;
                case TokenKind::BangEq:
                    violated = (hasLo && hasHi && iv.lo == pc.rhsVal && iv.hi == pc.rhsVal);
                    break;
                default: break;
            }
            if (violated) {
                const std::string rangeStr = (hasLo && hasHi && iv.lo == iv.hi)
                    ? std::to_string(iv.lo)
                    : ("[" + (hasLo ? std::to_string(iv.lo) : "-inf") + ", " +
                       (hasHi ? std::to_string(iv.hi) : "+inf") + "]");
                error(argExpr->span, "Precondition violation calling '" + displayTarget +
                                     "': argument '" + pc.paramName + "' has value " + rangeStr +
                                     ", violating 'require " + pc.text + "'");
            }
        }
    }

    static std::string exprFingerprint(const frontend::Expr* e) {
        e = unwrapGroup(e);
        if (!e) return {};
        return std::visit([](const auto& node) -> std::string {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, frontend::LiteralExpr>) {
                return std::string(node.value);
            } else if constexpr (std::is_same_v<T, frontend::IdentExpr>) {
                return std::string(node.name);
            } else if constexpr (std::is_same_v<T, frontend::MemberExpr>) {
                return exprFingerprint(node.object.get()) + "." + std::string(node.member);
            } else if constexpr (std::is_same_v<T, frontend::UnaryExpr>) {
                return "u:" + exprFingerprint(node.operand.get());
            } else if constexpr (std::is_same_v<T, frontend::BinaryExpr>) {
                return "(" + exprFingerprint(node.left.get()) + ":" + std::to_string(static_cast<int>(node.op)) + ":" + exprFingerprint(node.right.get()) + ")";
            } else if constexpr (std::is_same_v<T, frontend::CallExpr>) {
                std::string s = exprFingerprint(node.callee.get()) + "(";
                for (size_t i = 0; i < node.args.size(); ++i) {
                    if (i > 0) s += ",";
                    s += exprFingerprint(node.args[i].value.get());
                }
                return s + ")";
            } else {
                return "?";
            }
        }, e->node);
    }

    static std::string stmtFingerprint(const frontend::Stmt* stmt) {
        if (!stmt) return {};
        if (const auto* del = std::get_if<frontend::DeleteStmt>(&stmt->node)) {
            if (const auto* did = std::get_if<frontend::IdentExpr>(&unwrapGroup(del->target.get())->node)) {
                return "delete:" + std::string(did->name);
            }
            return {};
        }
        const auto* es = std::get_if<frontend::ExprStmt>(&stmt->node);
        if (!es || !es->expr) return {};
        const frontend::Expr* e = unwrapGroup(es->expr.get());
        std::string argsKey;
        if (const auto* call = std::get_if<frontend::CallExpr>(&e->node)) {
            for (size_t i = 0; i < call->args.size(); ++i) {
                if (i > 0) argsKey += ",";
                argsKey += exprFingerprint(call->args[i].value.get());
            }
            e = unwrapGroup(call->callee.get());
        }
        if (const auto* mem = std::get_if<frontend::MemberExpr>(&e->node)) {
            if (mem->member == "throw") return {};
            if (const auto* id = std::get_if<frontend::IdentExpr>(&unwrapGroup(mem->object.get())->node)) {
                return "call:" + std::string(id->name) + "." + std::string(mem->member) + "(" + argsKey + ")";
            }
            return "call:" + std::string(mem->member) + "(" + argsKey + ")";
        }
        if (const auto* id = std::get_if<frontend::IdentExpr>(&e->node)) {
            return "call:" + std::string(id->name) + "(" + argsKey + ")";
        }
        return {};
    }

    static std::string_view simpleNullCheckVar(const frontend::Expr* cond, bool& outIsEqNull) noexcept {
        cond = unwrapGroup(cond);
        if (!cond) return {};
        const auto* bin = std::get_if<frontend::BinaryExpr>(&cond->node);
        if (!bin || (bin->op != TokenKind::EqEq && bin->op != TokenKind::BangEq)) return {};
        const frontend::Expr* varSide = nullptr;
        if (isNullLit(bin->right.get())) varSide = unwrapGroup(bin->left.get());
        else if (isNullLit(bin->left.get())) varSide = unwrapGroup(bin->right.get());
        if (!varSide) return {};
        const auto* id = std::get_if<frontend::IdentExpr>(&varSide->node);
        if (!id) return {};
        outIsEqNull = (bin->op == TokenKind::EqEq);
        return id->name;
    }

    static bool isStringLiteralExpr(const frontend::Expr* e) noexcept {
        e = unwrapGroup(e);
        if (!e) return false;
        if (const auto* lit = std::get_if<frontend::LiteralExpr>(&e->node)) {
            return lit->kind == TokenKind::StringLiteral;
        }
        return false;
    }

    static bool hasStringLiteralInPlus(const frontend::Expr* e) noexcept {
        e = unwrapGroup(e);
        if (!e) return false;
        if (isStringLiteralExpr(e)) return true;
        if (const auto* bin = std::get_if<frontend::BinaryExpr>(&e->node); bin && bin->op == TokenKind::Plus) {
            return hasStringLiteralInPlus(bin->left.get()) || hasStringLiteralInPlus(bin->right.get());
        }
        return false;
    }

    static bool isAllStringLiterals(const frontend::Expr* e) noexcept {
        e = unwrapGroup(e);
        if (!e) return false;
        if (isStringLiteralExpr(e)) return true;
        if (const auto* bin = std::get_if<frontend::BinaryExpr>(&e->node); bin && bin->op == TokenKind::Plus) {
            return isAllStringLiterals(bin->left.get()) && isAllStringLiterals(bin->right.get());
        }
        return false;
    }

    static const frontend::Stmt* singleStmtOf(const frontend::Stmt* s) noexcept {
        if (!s) return nullptr;
        if (const auto* blk = std::get_if<frontend::BlockStmt>(&s->node)) {
            if (blk->statements.size() == 1) return blk->statements[0].get();
            return nullptr;
        }
        return s;
    }

    static const frontend::Stmt* lastStmtOf(const frontend::Stmt* s) noexcept {
        if (!s) return nullptr;
        if (const auto* blk = std::get_if<frontend::BlockStmt>(&s->node)) {
            if (blk->statements.empty()) return nullptr;
            return blk->statements.back().get();
        }
        return s;
    }

    void warn(core::Span span, std::string msg) {
        auto& sink = diagSink_ ? *diagSink_ : ctx_.diagnostics;
        sink.push_back(SemaDiagnostic{
            .message = std::move(msg),
            .span = span,
            .isWarning = true
        });
    }

    // Fast branch-sensitive leak check for `manual` locals. Zero overhead when method has no manual vars.
    void checkManualBranchLeaks(const frontend::Stmt& rootBody) {
        std::unordered_map<std::string_view, core::Span> manualDecls;
        auto scan = [&](auto&& self, const frontend::Stmt* st) -> void {
            if (!st) return;
            std::visit([&](const auto& node) {
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, frontend::VarDeclStmt>) {
                    if (auto it = ctx_.resolvedVars.find(&node);
                        it != ctx_.resolvedVars.end() && it->second.color == MemoryColor::Manual) {
                        const bool isNullInit = node.initializer &&
                            std::holds_alternative<frontend::LiteralExpr>(node.initializer->node) &&
                            std::get<frontend::LiteralExpr>(node.initializer->node).kind == frontend::TokenKind::KwNull;
                        if (!isNullInit) manualDecls.emplace(node.name, st->span);
                    }
                } else if constexpr (std::is_same_v<T, frontend::BlockStmt>) {
                    for (const auto& s : node.statements) self(self, s.get());
                } else if constexpr (std::is_same_v<T, frontend::IfStmt>) {
                    for (const auto& br : node.branches) self(self, br.body.get());
                    self(self, node.elseBranch.get());
                } else if constexpr (std::is_same_v<T, frontend::WhileStmt>) {
                    self(self, node.body.get());
                } else if constexpr (std::is_same_v<T, frontend::DoWhileStmt>) {
                    self(self, node.body.get());
                } else if constexpr (std::is_same_v<T, frontend::ForInStmt>) {
                    self(self, node.body.get());
                } else if constexpr (std::is_same_v<T, frontend::ForCStmt>) {
                    self(self, node.body.get());
                } else if constexpr (std::is_same_v<T, frontend::TryStmt>) {
                    self(self, node.body.get());
                    for (const auto& c : node.catches) self(self, c.body.get());
                }
            }, st->node);
        };
        scan(scan, &rootBody);
        if (manualDecls.empty()) return;

        // Track variables protected by `defer { delete x; }`
        std::unordered_set<std::string_view> deferredVars;
        auto scanDefers = [&](auto&& self, const frontend::Stmt* st, bool inDefer) -> void {
            if (!st) return;
            std::visit([&](const auto& node) {
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, frontend::DeferStmt>) {
                    self(self, node.body.get(), true);
                } else if constexpr (std::is_same_v<T, frontend::DeleteStmt>) {
                    if (inDefer && node.target) {
                        if (const auto* id = std::get_if<frontend::IdentExpr>(&node.target->node)) {
                            if (manualDecls.contains(id->name)) deferredVars.insert(id->name);
                        }
                    }
                } else if constexpr (std::is_same_v<T, frontend::BlockStmt>) {
                    for (const auto& s : node.statements) self(self, s.get(), inDefer);
                } else if constexpr (std::is_same_v<T, frontend::IfStmt>) {
                    for (const auto& br : node.branches) self(self, br.body.get(), inDefer);
                    self(self, node.elseBranch.get(), inDefer);
                }
            }, st->node);
        };
        scanDefers(scanDefers, &rootBody, false);

        using StateMap = std::unordered_map<std::string_view, bool>; // true = alive, false = disposed
        std::unordered_set<std::string_view> reportedPartial;
        auto eval = [&](auto&& self, const frontend::Stmt* st, StateMap& alive) -> bool {
            // returns true if control flow unconditionally exits (return/throw)
            if (!st) return false;
            return std::visit([&](const auto& node) -> bool {
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, frontend::BlockStmt>) {
                    for (const auto& s : node.statements) {
                        if (self(self, s.get(), alive)) return true;
                    }
                    return false;
                } else if constexpr (std::is_same_v<T, frontend::VarDeclStmt>) {
                    if (manualDecls.contains(node.name)) alive[node.name] = true;
                    return false;
                } else if constexpr (std::is_same_v<T, frontend::DeleteStmt>) {
                    if (node.target) {
                        if (const auto* id = std::get_if<frontend::IdentExpr>(&node.target->node)) {
                            if (alive.contains(id->name)) alive[id->name] = false;
                        }
                    }
                    return false;
                } else if constexpr (std::is_same_v<T, frontend::ReturnStmt>) {
                    for (const auto& v : node.values) {
                        if (!v) continue;
                        if (const auto* id = std::get_if<frontend::IdentExpr>(&v->node)) {
                            if (alive.contains(id->name)) alive[id->name] = false;
                        }
                    }
                    return true;
                } else if constexpr (std::is_same_v<T, frontend::IfStmt>) {
                    std::vector<StateMap> branchStates;
                    for (const auto& br : node.branches) {
                        StateMap bs = alive;
                        const bool exits = self(self, br.body.get(), bs);
                        if (!exits) branchStates.push_back(std::move(bs));
                    }
                    StateMap elseState = alive;
                    if (node.elseBranch) {
                        const bool exits = self(self, node.elseBranch.get(), elseState);
                        if (!exits) branchStates.push_back(std::move(elseState));
                    } else {
                        branchStates.push_back(elseState);
                    }
                    if (!branchStates.empty()) {
                        for (const auto& [name, wasAlive] : alive) {
                            if (!wasAlive || deferredVars.contains(name)) continue;
                            bool anyAlive = false;
                            bool anyDisposed = false;
                            for (const auto& bs : branchStates) {
                                if (auto bit = bs.find(name); bit != bs.end()) {
                                    if (bit->second) anyAlive = true;
                                    else anyDisposed = true;
                                }
                            }
                            if (anyAlive && anyDisposed && reportedPartial.insert(name).second) {
                                error(st->span,
                                      "Manual variable '" + std::string(name) +
                                      "' is not freed on all control-flow paths; use 'defer { delete " +
                                      std::string(name) + "; }' or free it in every branch");
                            }
                            alive[name] = anyAlive;
                        }
                    }
                    return false;
                } else if constexpr (std::is_same_v<T, frontend::ExprStmt>) {
                    // Check for collection store / assignment moving manual variable
                    if (node.expr) {
                        if (const auto* bin = std::get_if<frontend::BinaryExpr>(&node.expr->node);
                            bin && bin->op == frontend::TokenKind::Assign && bin->right) {
                            if (const auto* rid = std::get_if<frontend::IdentExpr>(&bin->right->node)) {
                                if (alive.contains(rid->name)) alive[rid->name] = false;
                            }
                        } else if (const auto* call = std::get_if<frontend::CallExpr>(&node.expr->node)) {
                            for (const auto& a : call->args) {
                                if (!a.value) continue;
                                if (const auto* aid = std::get_if<frontend::IdentExpr>(&a.value->node)) {
                                    if (alive.contains(aid->name)) alive[aid->name] = false;
                                }
                            }
                        }
                    }
                    return false;
                } else {
                    return false;
                }
            }, st->node);
        };
        StateMap init;
        (void)eval(eval, &rootBody, init);
    }

    IntInterval evalInterval(const frontend::Expr* expr, const AbstractEnv& env) {
        expr = unwrapGroup(expr);
        if (!expr) return IntInterval::top();

        if (const auto* lit = std::get_if<frontend::LiteralExpr>(&expr->node)) {
            if (lit->kind == TokenKind::IntLiteral) {
                if (auto v = parseIntLiteral(lit->value)) return IntInterval::exact(*v);
            }
            return IntInterval::top();
        }
        if (const auto* id = std::get_if<frontend::IdentExpr>(&expr->node)) {
            if (const VarState* st = env.lookup(id->name)) return st->interval;
            return IntInterval::top();
        }
        if (const auto* un = std::get_if<frontend::UnaryExpr>(&expr->node)) {
            const IntInterval op = evalInterval(un->operand.get(), env);
            if (un->op == TokenKind::Minus) return IntInterval::neg(op);
            if (un->op == TokenKind::Plus)  return op;
            return IntInterval::top();
        }
        if (const auto* bin = std::get_if<frontend::BinaryExpr>(&expr->node)) {
            const IntInterval l = evalInterval(bin->left.get(), env);
            const IntInterval r = evalInterval(bin->right.get(), env);
            switch (bin->op) {
                case TokenKind::Plus:    return IntInterval::add(l, r);
                case TokenKind::Minus:   return IntInterval::sub(l, r);
                case TokenKind::Star:    return IntInterval::mul(l, r);
                case TokenKind::Percent: return IntInterval::mod(l, r);
                default:                 return IntInterval::top();
            }
        }
        return IntInterval::top();
    }

    TriBool evalCondition(const frontend::Expr* expr, const AbstractEnv& env) {
        expr = unwrapGroup(expr);
        if (!expr) return TriBool::Unknown;

        bool bLit = false;
        if (isBoolLit(expr, bLit)) return bLit ? TriBool::AlwaysTrue : TriBool::AlwaysFalse;

        if (const auto* id = std::get_if<frontend::IdentExpr>(&expr->node)) {
            if (const VarState* st = env.lookup(id->name)) return st->boolVal;
            return TriBool::Unknown;
        }
        if (const auto* un = std::get_if<frontend::UnaryExpr>(&expr->node)) {
            if (un->op == TokenKind::Bang) {
                const TriBool inner = evalCondition(un->operand.get(), env);
                if (inner == TriBool::AlwaysTrue)  return TriBool::AlwaysFalse;
                if (inner == TriBool::AlwaysFalse) return TriBool::AlwaysTrue;
            }
            return TriBool::Unknown;
        }
        if (const auto* bin = std::get_if<frontend::BinaryExpr>(&expr->node)) {
            if (bin->op == TokenKind::AndAnd) {
                const TriBool l = evalCondition(bin->left.get(), env);
                if (l == TriBool::AlwaysFalse) return TriBool::AlwaysFalse;
                AbstractEnv rEnv = env;
                refine(bin->left.get(), true, rEnv);
                const TriBool r = evalCondition(bin->right.get(), rEnv);
                if (l == TriBool::AlwaysTrue) return r;
                if (r == TriBool::AlwaysFalse) return TriBool::AlwaysFalse;
                return TriBool::Unknown;
            }
            if (bin->op == TokenKind::OrOr) {
                const TriBool l = evalCondition(bin->left.get(), env);
                if (l == TriBool::AlwaysTrue) return TriBool::AlwaysTrue;
                AbstractEnv rEnv = env;
                refine(bin->left.get(), false, rEnv);
                const TriBool r = evalCondition(bin->right.get(), rEnv);
                if (l == TriBool::AlwaysFalse) return r;
                if (r == TriBool::AlwaysTrue) return TriBool::AlwaysTrue;
                return TriBool::Unknown;
            }
            if (bin->op == TokenKind::EqEq || bin->op == TokenKind::BangEq) {
                const frontend::Expr* varSide = nullptr;
                if (isNullLit(bin->right.get())) varSide = unwrapGroup(bin->left.get());
                else if (isNullLit(bin->left.get())) varSide = unwrapGroup(bin->right.get());
                if (varSide) {
                    if (const auto* id = std::get_if<frontend::IdentExpr>(&varSide->node)) {
                        if (const VarState* st = env.lookup(id->name)) {
                            const bool isEq = (bin->op == TokenKind::EqEq);
                            if (st->nullState == NullState::DefinitelyNull)
                                return isEq ? TriBool::AlwaysTrue : TriBool::AlwaysFalse;
                            if (st->nullState == NullState::DefinitelyNonNull)
                                return isEq ? TriBool::AlwaysFalse : TriBool::AlwaysTrue;
                        }
                    }
                    return TriBool::Unknown;
                }
            }
            if (isRelOp(bin->op)) {
                const IntInterval l = evalInterval(bin->left.get(), env);
                const IntInterval r = evalInterval(bin->right.get(), env);
                return IntInterval::evalRel(l, bin->op, r);
            }
        }
        return TriBool::Unknown;
    }

    void refine(const frontend::Expr* expr, bool truth, AbstractEnv& env) {
        expr = unwrapGroup(expr);
        if (!expr) return;
        if (const auto* id = std::get_if<frontend::IdentExpr>(&expr->node)) {
            env.getOrCreate(id->name).boolVal = truth ? TriBool::AlwaysTrue : TriBool::AlwaysFalse;
            return;
        }
        if (const auto* un = std::get_if<frontend::UnaryExpr>(&expr->node)) {
            if (un->op == TokenKind::Bang) refine(un->operand.get(), !truth, env);
            return;
        }
        if (const auto* bin = std::get_if<frontend::BinaryExpr>(&expr->node)) {
            if (bin->op == TokenKind::AndAnd && truth) {
                refine(bin->left.get(), true, env);
                refine(bin->right.get(), true, env);
                return;
            }
            if (bin->op == TokenKind::OrOr && !truth) {
                refine(bin->left.get(), false, env);
                refine(bin->right.get(), false, env);
                return;
            }
            if (bin->op == TokenKind::EqEq || bin->op == TokenKind::BangEq) {
                const frontend::Expr* varSide = nullptr;
                if (isNullLit(bin->right.get())) varSide = unwrapGroup(bin->left.get());
                else if (isNullLit(bin->left.get())) varSide = unwrapGroup(bin->right.get());
                if (varSide) {
                    if (const auto* id = std::get_if<frontend::IdentExpr>(&varSide->node)) {
                        const bool isEq = (bin->op == TokenKind::EqEq);
                        const bool wantNull = (isEq == truth);
                        VarState& st = env.getOrCreate(id->name);
                        const NullState target = wantNull ? NullState::DefinitelyNull : NullState::DefinitelyNonNull;
                        if (st.nullState == NullState::MaybeNull || st.nullState == target) {
                            st.nullState = target;
                        } else {
                            st.nullState = NullState::Bottom;
                        }
                    }
                    return;
                }
            }
            if (isRelOp(bin->op)) {
                const frontend::Expr* l = unwrapGroup(bin->left.get());
                const frontend::Expr* r = unwrapGroup(bin->right.get());
                const auto* lid = std::get_if<frontend::IdentExpr>(&l->node);
                const auto* rid = std::get_if<frontend::IdentExpr>(&r->node);
                if (lid) {
                    const IntInterval rIv = evalInterval(r, env);
                    VarState& st = env.getOrCreate(lid->name);
                    st.interval = truth ? IntInterval::refineTrue(st.interval, bin->op, rIv)
                                        : IntInterval::refineFalse(st.interval, bin->op, rIv);
                }
                if (rid) {
                    const IntInterval lIv = evalInterval(l, env);
                    const TokenKind flipped = flipRelOp(bin->op);
                    VarState& st = env.getOrCreate(rid->name);
                    st.interval = truth ? IntInterval::refineTrue(st.interval, flipped, lIv)
                                        : IntInterval::refineFalse(st.interval, flipped, lIv);
                }
            }
        }
    }

    void checkExprSafety(const frontend::Expr* expr, AbstractEnv& env) {
        if (!expr) return;
        std::visit([&](const auto& node) {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, frontend::BinaryExpr>) {
                if (node.op == TokenKind::Slash || node.op == TokenKind::Percent) {
                    const IntInterval rhs = evalInterval(node.right.get(), env);
                    if (rhs.isExact() && rhs.lo == 0) {
                        warn(expr->span,
                             node.op == TokenKind::Slash
                                 ? "Division by zero: divisor is statically proven to be 0"
                                 : "Modulo by zero: divisor is statically proven to be 0");
                    }
                }
                if (node.op == TokenKind::Assign && node.left) {
                    checkExprSafety(node.right.get(), env);
                    if (const auto* id = std::get_if<frontend::IdentExpr>(&unwrapGroup(node.left.get())->node)) {
                        applyAssignment(id->name, node.right.get(), env);
                    }
                    return;
                }
                if (node.op == TokenKind::PlusEq || node.op == TokenKind::MinusEq ||
                    node.op == TokenKind::StarEq) {
                    checkExprSafety(node.right.get(), env);
                    if (const auto* id = std::get_if<frontend::IdentExpr>(&unwrapGroup(node.left.get())->node)) {
                        VarState& st = env.getOrCreate(id->name);
                        const IntInterval r = evalInterval(node.right.get(), env);
                        if (node.op == TokenKind::PlusEq)  st.interval = IntInterval::add(st.interval, r);
                        if (node.op == TokenKind::MinusEq) st.interval = IntInterval::sub(st.interval, r);
                        if (node.op == TokenKind::StarEq)  st.interval = IntInterval::mul(st.interval, r);
                        st.boolVal = TriBool::Unknown;
                    }
                    return;
                }
                if (!node.isInterpolated && node.op == TokenKind::Plus && loopDepth_ == 0 &&
                    hasStringLiteralInPlus(expr) && !isAllStringLiterals(expr)) {
                    const uint64_t key = (static_cast<uint64_t>(expr->span.line) << 32) | expr->span.column;
                    if (warnedConcatKeys_.insert(key).second) {
                        warn(expr->span,
                             "Consider using string interpolation '\"$[expr]\"' instead of string concatenation");
                    }
                }
                checkExprSafety(node.left.get(), env);
                checkExprSafety(node.right.get(), env);
            } else if constexpr (std::is_same_v<T, frontend::IndexExpr>) {
                checkExprSafety(node.object.get(), env);
                checkExprSafety(node.index.get(), env);
                if (const auto* objId = std::get_if<frontend::IdentExpr>(&unwrapGroup(node.object.get())->node)) {
                    if (const VarState* objSt = env.lookup(objId->name); objSt && objSt->knownArrayLen) {
                        const IntInterval idxIv = evalInterval(node.index.get(), env);
                        const int64_t len = *objSt->knownArrayLen;
                        if (!idxIv.isEmpty() && (idxIv.hi < 0 || idxIv.lo >= len)) {
                            warn(expr->span,
                                 "Array index is statically out of bounds for '" + std::string(objId->name) +
                                 "' of length " + std::to_string(len));
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, frontend::UnaryExpr>) {
                if (node.op == TokenKind::PlusPlus || node.op == TokenKind::MinusMinus) {
                    if (const auto* id = std::get_if<frontend::IdentExpr>(&unwrapGroup(node.operand.get())->node)) {
                        VarState& st = env.getOrCreate(id->name);
                        st.interval = (node.op == TokenKind::PlusPlus)
                            ? IntInterval::add(st.interval, IntInterval::exact(1))
                            : IntInterval::sub(st.interval, IntInterval::exact(1));
                    }
                }
                checkExprSafety(node.operand.get(), env);
            } else if constexpr (std::is_same_v<T, frontend::GroupingExpr>) {
                checkExprSafety(node.inner.get(), env);
            } else if constexpr (std::is_same_v<T, frontend::CallExpr>) {
                checkExprSafety(node.callee.get(), env);
                for (const auto& a : node.args) checkExprSafety(a.value.get(), env);
                checkCallContractsAndEffects(node, expr->span, env);
            } else if constexpr (std::is_same_v<T, frontend::MemberExpr>) {
                checkExprSafety(node.object.get(), env);
            } else if constexpr (std::is_same_v<T, frontend::WhenExpr>) {
                analyzeWhen(*node.subject, node.branches, env);
            } else if constexpr (std::is_same_v<T, frontend::TernaryExpr>) {
                checkExprSafety(node.condition.get(), env);
                bool isEqNull = false;
                const std::string_view vName = simpleNullCheckVar(node.condition.get(), isEqNull);
                if (!vName.empty()) {
                    const frontend::Expr* identBranch = isEqNull ? unwrapGroup(node.elseExpr.get()) : unwrapGroup(node.thenExpr.get());
                    if (identBranch) {
                        if (const auto* bid = std::get_if<frontend::IdentExpr>(&identBranch->node);
                            bid && bid->name == vName) {
                            warn(expr->span,
                                 "Consider replacing null-check ternary with '" + std::string(vName) + " ?? <fallback>'");
                        }
                    }
                }
                checkExprSafety(node.thenExpr.get(), env);
                checkExprSafety(node.elseExpr.get(), env);
            }
        }, expr->node);
    }

    void applyAssignment(std::string_view name, const frontend::Expr* rhs, AbstractEnv& env) {
        rhs = unwrapGroup(rhs);
        if ((currentIsPure_ || (currentHasEffects_ && (currentAllowedEffectMask_ & kEffectSTATE) == 0)) &&
            currentClassManageFields_.contains(name)) {
            if (currentIsPure_) {
                error(rhs ? rhs->span : core::Span{},
                      "Pure method '" + std::string(currentMethodName_) +
                      "' cannot mutate global 'class-manage' field '" + std::string(name) + "'");
            } else {
                error(rhs ? rhs->span : core::Span{},
                      "Method '" + std::string(currentMethodName_) +
                      "' performs undeclared STATE effect by mutating 'class-manage' field '" +
                      std::string(name) + "'; add 'Effect.STATE' to '*effects'");
            }
        }
        VarState& st = env.getOrCreate(name);
        if (!rhs) {
            st = VarState{};
            return;
        }
        st.interval = evalInterval(rhs, env);
        st.boolVal = evalCondition(rhs, env);
        st.knownArrayLen.reset();
        if (isNullLit(rhs)) {
            st.nullState = NullState::DefinitelyNull;
        } else if (const auto* arr = std::get_if<frontend::ArrayLiteralExpr>(&rhs->node)) {
            st.nullState = NullState::DefinitelyNonNull;
            st.knownArrayLen = static_cast<int64_t>(arr->elements.size());
        } else if (std::holds_alternative<frontend::LiteralExpr>(rhs->node) ||
                   std::holds_alternative<frontend::NewExpr>(rhs->node)) {
            st.nullState = NullState::DefinitelyNonNull;
        } else if (const auto* rid = std::get_if<frontend::IdentExpr>(&rhs->node)) {
            if (const VarState* rs = env.lookup(rid->name)) {
                st.nullState = rs->nullState;
                st.knownArrayLen = rs->knownArrayLen;
            } else {
                st.nullState = NullState::MaybeNull;
            }
        } else {
            st.nullState = NullState::MaybeNull;
        }
    }

    void analyzeWhen(const frontend::Expr& subject,
                     const std::vector<frontend::WhenBranch>& branches,
                     AbstractEnv& env) {
        checkExprSafety(&subject, env);
        const IntInterval subjIv = evalInterval(&subject, env);
        IntervalSet coveredInts;
        std::vector<std::vector<TupleSlotPat>> prevTuples;

        for (const auto& br : branches) {
            const bool hasGuard = (br.guard != nullptr);
            if (br.isOther) {
                if (!subjIv.isEmpty() && !subjIv.isTop() && coveredInts.covers(subjIv)) {
                    warn(br.span,
                         "Unreachable 'when' branch: integer range [" + std::to_string(subjIv.lo) +
                         ", " + std::to_string(subjIv.hi) + "] is already fully covered");
                }
            } else if (!br.typePattern && !br.phasePattern) {
                for (const auto& pat : br.patterns) {
                    if (!pat) continue;
                    if (const auto* range = std::get_if<frontend::RangeExpr>(&pat->node)) {
                        const IntInterval sIv = evalInterval(range->start.get(), env);
                        const IntInterval eIv = evalInterval(range->end.get(), env);
                        if (sIv.isExact() && eIv.isExact()) {
                            const int64_t lo = sIv.lo;
                            const int64_t hi = range->isExclusive ? satSub(eIv.hi, 1) : eIv.hi;
                            if (lo <= hi) {
                                if (!subjIv.isEmpty() && !subjIv.isTop() &&
                                    (hi < subjIv.lo || lo > subjIv.hi)) {
                                    warn(pat->span,
                                         "Unreachable 'when' branch: range [" + std::to_string(lo) + ", " +
                                         std::to_string(hi) + "] is outside subject range [" +
                                         std::to_string(subjIv.lo) + ", " + std::to_string(subjIv.hi) + "]");
                                } else if (coveredInts.covers(lo, hi)) {
                                    warn(pat->span,
                                         "Unreachable 'when' branch: range [" + std::to_string(lo) + ", " +
                                         std::to_string(hi) + "] is already covered by earlier branches");
                                }
                                if (!hasGuard) coveredInts.add(lo, hi);
                            }
                        }
                    } else if (const auto* lit = std::get_if<frontend::LiteralExpr>(&pat->node);
                               lit && lit->kind == TokenKind::IntLiteral) {
                        if (auto v = parseIntLiteral(lit->value)) {
                            if (!subjIv.isEmpty() && !subjIv.isTop() && !subjIv.contains(*v)) {
                                warn(pat->span,
                                     "Unreachable 'when' branch: value " + std::to_string(*v) +
                                     " is outside subject range [" + std::to_string(subjIv.lo) +
                                     ", " + std::to_string(subjIv.hi) + "]");
                            } else if (coveredInts.covers(*v, *v)) {
                                warn(pat->span,
                                     "Unreachable 'when' branch: value " + std::to_string(*v) +
                                     " is already covered by an earlier range");
                            }
                            if (!hasGuard) coveredInts.add(*v, *v);
                        }
                    } else if (const auto* tup = std::get_if<frontend::TupleExpr>(&pat->node)) {
                        std::vector<TupleSlotPat> slots;
                        slots.reserve(tup->elements.size());
                        for (const auto& el : tup->elements) {
                            TupleSlotPat sp;
                            const frontend::Expr* u = unwrapGroup(el.get());
                            if (!u) {
                                sp.kind = TupleSlotPat::Kind::Wildcard;
                            } else if (const auto* id = std::get_if<frontend::IdentExpr>(&u->node)) {
                                if (id->name == "_" || env.lookup(id->name) == nullptr) {
                                    sp.kind = TupleSlotPat::Kind::Wildcard;
                                }
                            } else if (const auto* r = std::get_if<frontend::RangeExpr>(&u->node)) {
                                const IntInterval sIv = evalInterval(r->start.get(), env);
                                const IntInterval eIv = evalInterval(r->end.get(), env);
                                if (sIv.isExact() && eIv.isExact()) {
                                    sp.kind = TupleSlotPat::Kind::IntRange;
                                    sp.lo = sIv.lo;
                                    sp.hi = r->isExclusive ? satSub(eIv.hi, 1) : eIv.hi;
                                }
                            } else if (const auto* l = std::get_if<frontend::LiteralExpr>(&u->node)) {
                                if (l->kind == TokenKind::IntLiteral) {
                                    if (auto v = parseIntLiteral(l->value)) {
                                        sp.kind = TupleSlotPat::Kind::IntRange;
                                        sp.lo = *v;
                                        sp.hi = *v;
                                    }
                                } else if (l->kind == TokenKind::StringLiteral) {
                                    sp.kind = TupleSlotPat::Kind::ExactStr;
                                    sp.strVal = l->value;
                                } else if (l->kind == TokenKind::KwTrue || l->kind == TokenKind::KwFalse) {
                                    sp.kind = TupleSlotPat::Kind::ExactBool;
                                    sp.boolVal = (l->kind == TokenKind::KwTrue);
                                }
                            } else if (const auto* c = std::get_if<frontend::CastExpr>(&u->node)) {
                                if (auto it = ctx_.resolvedTypePatterns.find(&c->targetType);
                                    it != ctx_.resolvedTypePatterns.end()) {
                                    sp.kind = TupleSlotPat::Kind::TypePat;
                                    sp.typeId = it->second;
                                }
                            }
                            slots.push_back(sp);
                        }
                        for (const auto& prev : prevTuples) {
                            if (tupleSubsumes(ctx_, prev, slots)) {
                                warn(pat->span,
                                     "Unreachable 'when' branch: pattern is subsumed by an earlier branch");
                                break;
                            }
                        }
                        if (!hasGuard) prevTuples.push_back(std::move(slots));
                    }
                }
            }

            AbstractEnv brEnv = env;
            if (br.guard) checkExprSafety(br.guard.get(), brEnv);
            if (br.body) analyzeStmt(*br.body, brEnv);
            if (br.exprBody) checkExprSafety(br.exprBody.get(), brEnv);
        }
    }

    void analyzeStmt(const frontend::Stmt& stmt, AbstractEnv& env) {
        if (!env.reachable) return;
        std::visit([&](const auto& node) {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, frontend::BlockStmt>) {
                bool warnedDead = false;
                std::string_view cascadeRecv{};
                size_t cascadeRun = 0;
                core::Span cascadeStart{};
                for (size_t idx = 0; idx < node.statements.size(); ++idx) {
                    const auto& s = node.statements[idx];
                    if (!s) continue;
                    if (!env.reachable) {
                        if (!warnedDead) {
                            warn(s->span, "Unreachable statement after terminating control flow");
                            warnedDead = true;
                        }
                        continue;
                    }
                    // Pre-return throw-guard -> `ensure` (for idx > 0; idx == 0 is `require`)
                    if (idx > 0 && idx + 1 < node.statements.size()) {
                        if (const auto* ifs = std::get_if<frontend::IfStmt>(&s->node);
                            ifs && ifs->branches.size() == 1 && !ifs->elseBranch &&
                            stmtIsSingleThrow(ifs->branches[0].body.get()) &&
                            node.statements[idx + 1] &&
                            std::holds_alternative<frontend::ReturnStmt>(node.statements[idx + 1]->node)) {
                            warn(ifs->branches[0].span,
                                 "Consider replacing pre-return throw-guard with 'ensure <negated-condition>;'");
                        }
                    }
                    // Track cleanup immediately before `return` for `defer return` detection
                    if (std::holds_alternative<frontend::ReturnStmt>(s->node) && idx > 0) {
                        const std::string fp = stmtFingerprint(node.statements[idx - 1].get());
                        if (!fp.empty()) {
                            returnCleanups_.emplace_back(fp, node.statements[idx - 1]->span);
                        }
                    }
                    // Idiom hint: >= 3 consecutive method calls on the same receiver -> cascade `..`
                    const std::string_view recv = receiverIdentOfCall(s.get());
                    if (!recv.empty() && recv == cascadeRecv) {
                        ++cascadeRun;
                        if (cascadeRun == 3) {
                            warn(cascadeStart,
                                 "Consider chaining consecutive calls on '" + std::string(recv) +
                                 "' with cascade operator '..'");
                        }
                    } else {
                        cascadeRecv = recv;
                        cascadeRun = recv.empty() ? 0 : 1;
                        cascadeStart = s->span;
                    }
                    analyzeStmt(*s, env);
                }
            } else if constexpr (std::is_same_v<T, frontend::VarDeclStmt>) {
                checkExprSafety(node.initializer.get(), env);
                applyAssignment(node.name, node.initializer.get(), env);
            } else if constexpr (std::is_same_v<T, frontend::ExprStmt>) {
                checkExprSafety(node.expr.get(), env);
                if (isThrowExpr(node.expr.get())) {
                    env.reachable = false;
                }
            } else if constexpr (std::is_same_v<T, frontend::ReturnStmt>) {
                for (const auto& v : node.values) checkExprSafety(v.get(), env);
                env.reachable = false;
            } else if constexpr (std::is_same_v<T, frontend::LoopControlStmt>) {
                env.reachable = false;
            } else if constexpr (std::is_same_v<T, frontend::IfStmt>) {
                analyzeIf(node, env);
            } else if constexpr (std::is_same_v<T, frontend::WhileStmt>) {
                std::unordered_set<std::string_view> mutated;
                collectMutatedVarsInStmt(node.body.get(), mutated);
                for (const auto& v : mutated) {
                    VarState& st = env.getOrCreate(v);
                    st.interval = IntInterval::top();
                    st.boolVal = TriBool::Unknown;
                    st.nullState = NullState::MaybeNull;
                }
                checkExprSafety(node.condition.get(), env);
                AbstractEnv bodyEnv = env;
                refine(node.condition.get(), true, bodyEnv);
                ++loopDepth_;
                if (node.body) analyzeStmt(*node.body, bodyEnv);
                --loopDepth_;
                if (node.afterBranch) analyzeStmt(*node.afterBranch, env);
            } else if constexpr (std::is_same_v<T, frontend::DoWhileStmt>) {
                std::unordered_set<std::string_view> mutated;
                collectMutatedVarsInStmt(node.body.get(), mutated);
                for (const auto& v : mutated) {
                    VarState& st = env.getOrCreate(v);
                    st.interval = IntInterval::top();
                    st.boolVal = TriBool::Unknown;
                    st.nullState = NullState::MaybeNull;
                }
                ++loopDepth_;
                if (node.body) analyzeStmt(*node.body, env);
                --loopDepth_;
                checkExprSafety(node.condition.get(), env);
                if (node.afterBranch) analyzeStmt(*node.afterBranch, env);
            } else if constexpr (std::is_same_v<T, frontend::ForInStmt>) {
                std::unordered_set<std::string_view> mutated;
                collectMutatedVarsInStmt(node.body.get(), mutated);
                for (const auto& v : mutated) {
                    VarState& st = env.getOrCreate(v);
                    st.interval = IntInterval::top();
                    st.boolVal = TriBool::Unknown;
                    st.nullState = NullState::MaybeNull;
                }
                AbstractEnv bodyEnv = env;
                if (node.rangeEnd) {
                    const IntInterval sIv = evalInterval(node.startOrIterable.get(), env);
                    const IntInterval eIv = evalInterval(node.rangeEnd.get(), env);
                    const int64_t hi = node.isExclusive ? satSub(eIv.hi, 1) : eIv.hi;
                    VarState& iv = bodyEnv.getOrCreate(node.varName);
                    iv.interval = IntInterval::range(sIv.lo, hi);
                    iv.nullState = NullState::DefinitelyNonNull;
                }
                ++loopDepth_;
                if (node.body) analyzeStmt(*node.body, bodyEnv);
                --loopDepth_;
                if (node.afterBranch) analyzeStmt(*node.afterBranch, env);
            } else if constexpr (std::is_same_v<T, frontend::ForCStmt>) {
                if (node.init) analyzeStmt(*node.init, env);
                std::unordered_set<std::string_view> mutated;
                collectMutatedVarsInStmt(node.body.get(), mutated);
                collectMutatedVarsInExpr(node.step.get(), mutated);
                for (const auto& v : mutated) {
                    VarState& st = env.getOrCreate(v);
                    st.interval = IntInterval::top();
                    st.boolVal = TriBool::Unknown;
                }
                if (node.body) {
                    AbstractEnv bodyEnv = env;
                    ++loopDepth_;
                    analyzeStmt(*node.body, bodyEnv);
                    --loopDepth_;
                }
                if (node.afterBranch) analyzeStmt(*node.afterBranch, env);
            } else if constexpr (std::is_same_v<T, frontend::WhenStmt>) {
                analyzeWhen(*node.subject, node.branches, env);
            } else if constexpr (std::is_same_v<T, frontend::TryStmt>) {
                const std::string tryCleanupFp = stmtFingerprint(lastStmtOf(node.body.get()));
                auto checkHandlerDefer = [&](const frontend::Stmt* hBody) {
                    if (!hBody) return;
                    if (!tryCleanupFp.empty() && stmtFingerprint(lastStmtOf(hBody)) == tryCleanupFp) {
                        warn(lastStmtOf(hBody)->span,
                             "Duplicated cleanup on normal and exception paths; consider using 'defer always { ... }'");
                        return;
                    }
                    if (const auto* blk = std::get_if<frontend::BlockStmt>(&hBody->node); blk && blk->statements.size() >= 2) {
                        const size_t n = blk->statements.size();
                        if (stmtIsSingleThrow(blk->statements[n - 1].get())) {
                            const std::string cfp = stmtFingerprint(blk->statements[n - 2].get());
                            if (!cfp.empty()) {
                                warn(blk->statements[n - 2]->span,
                                     "Cleanup before rethrowing exception; consider using 'defer exception { ... }'");
                            }
                        }
                    }
                };
                checkHandlerDefer(node.elseBranch.get());
                for (const auto& c : node.catches) checkHandlerDefer(c.body.get());

                AbstractEnv tryEnv = env;
                if (node.body) analyzeStmt(*node.body, tryEnv);
                for (const auto& c : node.catches) {
                    AbstractEnv cEnv = env;
                    if (c.body) analyzeStmt(*c.body, cEnv);
                }
                if (node.elseBranch) {
                    AbstractEnv eEnv = env;
                    analyzeStmt(*node.elseBranch, eEnv);
                }
                if (node.afterBranch) analyzeStmt(*node.afterBranch, env);
            } else if constexpr (std::is_same_v<T, frontend::ArenaStmt>) {
                if (node.body) analyzeStmt(*node.body, env);
            } else if constexpr (std::is_same_v<T, frontend::ProvideStmt>) {
                if (node.body) analyzeStmt(*node.body, env);
            }
        }, stmt.node);
    }

    void analyzeIf(const frontend::IfStmt& ifs, AbstractEnv& env) {
        // Idiom hint: `if (v == null) v = value;` -> `v ?= value;`
        if (ifs.branches.size() == 1 && !ifs.elseBranch) {
            bool isEqNull = false;
            const std::string_view vName = simpleNullCheckVar(ifs.branches[0].condition.get(), isEqNull);
            if (!vName.empty() && isEqNull) {
                if (const frontend::Stmt* only = singleStmtOf(ifs.branches[0].body.get())) {
                    if (const auto* es = std::get_if<frontend::ExprStmt>(&only->node); es && es->expr) {
                        if (const auto* bin = std::get_if<frontend::BinaryExpr>(&unwrapGroup(es->expr.get())->node);
                            bin && bin->op == TokenKind::Assign && bin->left) {
                            if (const auto* lid = std::get_if<frontend::IdentExpr>(&unwrapGroup(bin->left.get())->node);
                                lid && lid->name == vName) {
                                warn(ifs.branches[0].span,
                                     "Consider replacing null-assignment guard with '" + std::string(vName) + " ?= <value>;'");
                            }
                        }
                    }
                }
            }
        }
        // Idiom hint: >= 3 branches all testing the same variable with == or `as` -> `when`
        if (ifs.branches.size() >= 3) {
            const std::string_view firstVar = testedVarInCond(ifs.branches[0].condition.get());
            if (!firstVar.empty()) {
                bool allSame = true;
                for (size_t i = 1; i < ifs.branches.size(); ++i) {
                    if (testedVarInCond(ifs.branches[i].condition.get()) != firstVar) {
                        allSame = false;
                        break;
                    }
                }
                if (allSame) {
                    warn(ifs.branches[0].span,
                         "Consider replacing chained 'if/else-if' on '" + std::string(firstVar) +
                         "' with 'when " + std::string(firstVar) + " { ... }'");
                }
            }
        }

        AbstractEnv fallEnv = env;
        AbstractEnv joinedExit;
        joinedExit.reachable = false;

        for (const auto& br : ifs.branches) {
            if (!fallEnv.reachable) {
                warn(br.span, "Unreachable 'else-if' branch: previous condition is always true");
                continue;
            }
            checkExprSafety(br.condition.get(), fallEnv);
            const TriBool condTruth = evalCondition(br.condition.get(), fallEnv);

            AbstractEnv thenEnv = fallEnv;
            refine(br.condition.get(), true, thenEnv);
            AbstractEnv nextFall = fallEnv;
            refine(br.condition.get(), false, nextFall);

            if (condTruth == TriBool::AlwaysFalse || thenEnv.hasContradiction()) {
                warn(br.condition ? br.condition->span : br.span,
                     "Condition is always false; branch is unreachable");
                thenEnv.reachable = false;
            } else if (condTruth == TriBool::AlwaysTrue) {
                warn(br.condition ? br.condition->span : br.span,
                     "Condition is always true");
                nextFall.reachable = false;
            }

            if (thenEnv.reachable && br.body) {
                analyzeStmt(*br.body, thenEnv);
            }
            if (thenEnv.reachable) {
                joinedExit = AbstractEnv::join(joinedExit, thenEnv);
            }
            fallEnv = std::move(nextFall);
        }

        if (ifs.elseBranch) {
            if (!fallEnv.reachable) {
                warn(ifs.elseBranch->span,
                     "Unreachable 'else' branch: previous condition is always true");
            } else {
                analyzeStmt(*ifs.elseBranch, fallEnv);
                joinedExit = AbstractEnv::join(joinedExit, fallEnv);
            }
        } else {
            joinedExit = AbstractEnv::join(joinedExit, fallEnv);
        }

        if (ifs.afterBranch && joinedExit.reachable) {
            analyzeStmt(*ifs.afterBranch, joinedExit);
        }
        env = std::move(joinedExit);
    }
};

} // namespace

// === IntInterval ===

IntInterval IntInterval::join(const IntInterval& a, const IntInterval& b) noexcept {
    if (a.isEmpty()) return b;
    if (b.isEmpty()) return a;
    return IntInterval{std::min(a.lo, b.lo), std::max(a.hi, b.hi)};
}

IntInterval IntInterval::meet(const IntInterval& a, const IntInterval& b) noexcept {
    if (a.isEmpty() || b.isEmpty()) return bottom();
    return range(std::max(a.lo, b.lo), std::min(a.hi, b.hi));
}

IntInterval IntInterval::add(const IntInterval& a, const IntInterval& b) noexcept {
    if (a.isEmpty() || b.isEmpty()) return bottom();
    return IntInterval{satAdd(a.lo, b.lo), satAdd(a.hi, b.hi)};
}

IntInterval IntInterval::sub(const IntInterval& a, const IntInterval& b) noexcept {
    if (a.isEmpty() || b.isEmpty()) return bottom();
    return IntInterval{satSub(a.lo, b.hi), satSub(a.hi, b.lo)};
}

IntInterval IntInterval::mul(const IntInterval& a, const IntInterval& b) noexcept {
    if (a.isEmpty() || b.isEmpty()) return bottom();
    const int64_t p1 = satMul(a.lo, b.lo);
    const int64_t p2 = satMul(a.lo, b.hi);
    const int64_t p3 = satMul(a.hi, b.lo);
    const int64_t p4 = satMul(a.hi, b.hi);
    return IntInterval{std::min({p1, p2, p3, p4}), std::max({p1, p2, p3, p4})};
}

IntInterval IntInterval::neg(const IntInterval& a) noexcept {
    if (a.isEmpty()) return bottom();
    const int64_t nLo = (a.hi == kMin) ? kMax : -a.hi;
    const int64_t nHi = (a.lo == kMin) ? kMax : -a.lo;
    return IntInterval{nLo, nHi};
}

IntInterval IntInterval::mod(const IntInterval& a, const IntInterval& b) noexcept {
    if (a.isEmpty() || b.isEmpty()) return bottom();
    if (b.isExact() && b.lo > 0 && a.lo >= 0) {
        return IntInterval{0, b.lo - 1};
    }
    return top();
}

TriBool IntInterval::evalRel(const IntInterval& lhs, TokenKind op, const IntInterval& rhs) noexcept {
    if (lhs.isEmpty() || rhs.isEmpty()) return TriBool::Unknown;
    switch (op) {
        case TokenKind::Less:
            if (lhs.hi < rhs.lo) return TriBool::AlwaysTrue;
            if (lhs.lo >= rhs.hi) return TriBool::AlwaysFalse;
            return TriBool::Unknown;
        case TokenKind::LessEq:
            if (lhs.hi <= rhs.lo) return TriBool::AlwaysTrue;
            if (lhs.lo > rhs.hi) return TriBool::AlwaysFalse;
            return TriBool::Unknown;
        case TokenKind::Greater:
            if (lhs.lo > rhs.hi) return TriBool::AlwaysTrue;
            if (lhs.hi <= rhs.lo) return TriBool::AlwaysFalse;
            return TriBool::Unknown;
        case TokenKind::GreaterEq:
            if (lhs.lo >= rhs.hi) return TriBool::AlwaysTrue;
            if (lhs.hi < rhs.lo) return TriBool::AlwaysFalse;
            return TriBool::Unknown;
        case TokenKind::EqEq:
            if (lhs.isExact() && rhs.isExact() && lhs.lo == rhs.lo) return TriBool::AlwaysTrue;
            if (lhs.hi < rhs.lo || rhs.hi < lhs.lo) return TriBool::AlwaysFalse;
            return TriBool::Unknown;
        case TokenKind::BangEq:
            if (lhs.isExact() && rhs.isExact() && lhs.lo == rhs.lo) return TriBool::AlwaysFalse;
            if (lhs.hi < rhs.lo || rhs.hi < lhs.lo) return TriBool::AlwaysTrue;
            return TriBool::Unknown;
        default:
            return TriBool::Unknown;
    }
}

IntInterval IntInterval::refineTrue(const IntInterval& x, TokenKind op, const IntInterval& rhs) noexcept {
    if (x.isEmpty() || rhs.isEmpty()) return bottom();
    switch (op) {
        case TokenKind::Less:         return meet(x, IntInterval{kMin, satSub(rhs.hi, 1)});
        case TokenKind::LessEq:    return meet(x, IntInterval{kMin, rhs.hi});
        case TokenKind::Greater:      return meet(x, IntInterval{satAdd(rhs.lo, 1), kMax});
        case TokenKind::GreaterEq: return meet(x, IntInterval{rhs.lo, kMax});
        case TokenKind::EqEq:   return meet(x, rhs);
        case TokenKind::BangEq:
            if (rhs.isExact()) {
                if (x.lo == rhs.lo && x.hi == rhs.lo) return bottom();
                if (x.lo == rhs.lo) return range(satAdd(x.lo, 1), x.hi);
                if (x.hi == rhs.lo) return range(x.lo, satSub(x.hi, 1));
            }
            return x;
        default:
            return x;
    }
}

IntInterval IntInterval::refineFalse(const IntInterval& x, TokenKind op, const IntInterval& rhs) noexcept {
    return refineTrue(x, negateRelOp(op), rhs);
}

// === IntervalSet ===

void IntervalSet::add(int64_t lo, int64_t hi) {
    if (lo > hi) return;
    intervals_.push_back(IntInterval{lo, hi});
    std::sort(intervals_.begin(), intervals_.end(), [](const IntInterval& a, const IntInterval& b) {
        return a.lo < b.lo || (a.lo == b.lo && a.hi < b.hi);
    });
    std::vector<IntInterval> merged;
    merged.reserve(intervals_.size());
    for (const auto& iv : intervals_) {
        if (merged.empty() || satAdd(merged.back().hi, 1) < iv.lo) {
            merged.push_back(iv);
        } else {
            merged.back().hi = std::max(merged.back().hi, iv.hi);
        }
    }
    intervals_ = std::move(merged);
}

bool IntervalSet::covers(int64_t lo, int64_t hi) const noexcept {
    if (lo > hi) return true;
    for (const auto& iv : intervals_) {
        if (iv.lo <= lo && hi <= iv.hi) return true;
        if (iv.lo > lo) return false;
    }
    return false;
}

// === FlowAnalyzer ===

void FlowAnalyzer::analyze(const std::vector<const frontend::Program*>& programs, SemaContext& ctx) {
    if (ctx.hasErrors()) return;
    MethodFlowRunner runner(ctx);
    // Pass 1: register interprocedural `require` preconditions across all user classes
    for (const frontend::Program* prog : programs) {
        if (!prog) continue;
        if (!prog->namespacePath.empty() && prog->namespacePath[0] == "feyrn") continue;
        for (const auto& decl : prog->declarations) {
            if (!decl) continue;
            if (const auto* cls = std::get_if<frontend::ClassDecl>(&decl->node)) {
                if (cls->isContract || cls->isTemplate || cls->isMark || cls->isMarkProcessor || cls->isProps) {
                    continue;
                }
                runner.registerPreconditions(*cls);
            }
        }
    }
    // Pass 2: collect user classes and analyze them in parallel (sequential automatically on 1-core CPUs)
    std::vector<std::pair<const frontend::ClassDecl*, core::Span>> userClasses;
    for (const frontend::Program* prog : programs) {
        if (!prog) continue;
        if (!prog->namespacePath.empty() && prog->namespacePath[0] == "feyrn") continue;
        for (const auto& decl : prog->declarations) {
            if (!decl) continue;
            if (const auto* cls = std::get_if<frontend::ClassDecl>(&decl->node)) {
                if (cls->isContract || cls->isTemplate || cls->isMark || cls->isMarkProcessor || cls->isProps) {
                    continue;
                }
                userClasses.emplace_back(cls, decl->span);
            }
        }
    }
    std::vector<std::vector<SemaDiagnostic>> perClassDiags(userClasses.size());
    core::parallelFor(userClasses.size(), [&](size_t idx) {
        const auto [cls, declSpan] = userClasses[idx];
        MethodFlowRunner localRunner(ctx);
        localRunner.copyPreconditionsFrom(runner);
        localRunner.setDiagSink(&perClassDiags[idx]);
        for (const auto& m : cls->methods) {
            localRunner.runMethod(*cls, m);
        }
        // Anti-artifact lint: `*Util` class containing only static `return when` enum switches
        if (declSpan.fileId < 0x8000u && cls->name.ends_with("Util") && !cls->methods.empty()) {
            bool allStaticWhen = true;
            for (const auto& m : cls->methods) {
                if (!m.isClassManage || m.isConstructor || m.isDestructor || !m.body) {
                    allStaticWhen = false;
                    break;
                }
                const auto* blk = std::get_if<frontend::BlockStmt>(&m.body->node);
                if (!blk || blk->statements.size() != 1) {
                    allStaticWhen = false;
                    break;
                }
                const auto* ret = std::get_if<frontend::ReturnStmt>(&blk->statements[0]->node);
                if (!ret || ret->values.size() != 1 || !ret->values[0] ||
                    !std::holds_alternative<frontend::WhenExpr>(ret->values[0]->node)) {
                    allStaticWhen = false;
                    break;
                }
            }
            if (allStaticWhen) {
                perClassDiags[idx].push_back(SemaDiagnostic{
                    .message = "Class '" + std::string(cls->name) +
                               "' only switches over an enum; Feyrn supports Java-style enums with fields, constructors, and methods directly inside 'enum'",
                    .span = declSpan,
                    .isWarning = true
                });
            }
        }
    }, 4);
    for (auto& diags : perClassDiags) {
        for (auto& d : diags) {
            ctx.diagnostics.push_back(std::move(d));
        }
    }
}

} // namespace feyrn::sema
