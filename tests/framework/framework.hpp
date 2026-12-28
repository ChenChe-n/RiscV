#pragma once

/// 测试侧骨架（库之外）：用例注册、按名过滤、统一报告。
/// 一份可执行文件挂一组用例，`ctest -R` 选可执行文件，命令行参数选
/// 文件内用例；检查失败抛出并计账，下一个用例照常跑。
/// 需要外部工具链的用例以返回码 77 报告跳过，ctest 据此计为 skipped。

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <string>
#include <system_error>
#include <vector>

#include "framework/test_vm.hpp"

namespace cvm2test {

    /// 检查失败的现场；不带格式化文本之外的负担
    struct check_failed {
        std::string what;
    };
    /// 用例声明的跳过：外部工具链缺失、上游用例不可汇编之类
    struct skipped {
        std::string why;
    };

    inline void check(bool ok, const std::string& what) {
        if (!ok)
            throw check_failed{what};
    }

    template <class A, class B>
    void check_eq(const A& a, const B& b, const std::string& what) {
        if (!(a == b))
            throw check_failed{std::format("{}（{} != {}）", what, a, b)};
    }

    /// 外部工具在不在 PATH 上；不在就跳过整个用例。
    /// 自己扫路径而不问 shell：宿主是哪一家的命令行不该影响判定，
    /// 也不该为此起一个子进程
    inline void require_tool(const char* prog) {
        const char* path = std::getenv("PATH");
        if (path == nullptr)
            throw skipped{std::string("找不到 ") + prog};
#ifdef _WIN32
        constexpr char sep = ';';
        const std::string exts[] = {"", ".exe", ".bat", ".cmd"};
#else
        constexpr char sep = ':';
        const std::string exts[] = {""};
#endif
        const std::string name = prog;
        std::string       rest = path;
        for (;;) {
            const std::size_t cut = rest.find(sep);
            const std::string dir = rest.substr(0, cut);
            if (!dir.empty())
                for (const auto& ext : exts) {
                    std::error_code ec;
                    if (std::filesystem::is_regular_file(std::filesystem::path(dir) / (name + ext), ec))
                        return;
                }
            if (cut == std::string::npos)
                break;
            rest.erase(0, cut + 1);
        }
        throw skipped{std::string("找不到 ") + prog};
    }

    using case_fn = void (*)();

    struct case_entry {
        const char* name;
        case_fn     fn;
    };

    inline std::vector<case_entry>& cases() {
        static std::vector<case_entry> v;
        return v;
    }

    struct registrar {
        registrar(const char* name, case_fn fn) {
            cases().push_back({name, fn});
        }
    };

    /// 统计并报告；过滤是子串匹配，给空串即全部
    inline int main_all(int argc, char** argv) {
        const char* filter = argc > 1 ? argv[1] : "";
        int         pass = 0, fail = 0, skip = 0;
        for (const auto& c : cases()) {
            if (filter[0] != '\0' && std::strstr(c.name, filter) == nullptr)
                continue;
            try {
                c.fn();
                ++pass;
                std::printf("PASS  %s\n", c.name);
            } catch (const skipped& s) {
                ++skip;
                std::printf("SKIP  %s  %s\n", c.name, s.why.c_str());
            } catch (const check_failed& e) {
                ++fail;
                std::printf("FAIL  %s  %s\n", c.name, e.what.c_str());
            } catch (const std::exception& e) {
                ++fail;
                std::printf("FAIL  %s  异常：%s\n", c.name, e.what());
            }
        }
        std::printf("---- 通过 %d / 失败 %d / 跳过 %d\n", pass, fail, skip);
        if (fail != 0)
            return 1;
        if (pass == 0 && skip != 0)
            return 77; // 整个文件都没跑起来：ctest 计 skipped
        return 0;
    }

} // namespace cvm2test

/// 注册一个用例；名字同时是命令行过滤的关键字
#define CVMT_CASE(name)                                                        \
    static void cvmt_case_##name();                                            \
    static ::cvm2test::registrar cvmt_reg_##name{#name, cvmt_case_##name};      \
    static void cvmt_case_##name()
