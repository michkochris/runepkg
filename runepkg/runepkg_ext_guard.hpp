/******************************************************************************
- Filename:    runepkg_ext_guard.hpp
- Author:      <michkochris@gmail.com>
- Date:        2026-12-20
- Description: RAII Transaction Guard for Tier 2 C++ FFI transactional safety
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef RUNEPKG_EXT_GUARD_HPP
#define RUNEPKG_EXT_GUARD_HPP

#include "runepkg_ext_compat.hpp"
#include <string>
#include <exception>

namespace runepkg {

class RunepkgTransactionGuard {
private:
    TransactionContext* ctx_;
    bool committed_;

public:
    explicit RunepkgTransactionGuard(TransactionContext* ctx, const std::string& pkg_name = "", const std::string& version = "");
    ~RunepkgTransactionGuard();

    void commit();
    TransactionContext* context() const { return ctx_; }

    RunepkgTransactionGuard(const RunepkgTransactionGuard&) = delete;
    RunepkgTransactionGuard& operator=(const RunepkgTransactionGuard&) = delete;
};

} // namespace runepkg

#endif /* RUNEPKG_EXT_GUARD_HPP */
