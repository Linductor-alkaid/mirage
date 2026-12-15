#pragma once

#include <mira/model_gateway.hpp>
#include <mirage/integration/model_layer.hpp>

namespace mirage::integration::detail {

std::vector<mira::ContextItem> select_dialog_history(mira::SessionId session,
                                                     std::span<const DialogHistoryTurn>,
                                                     const std::string &query,
                                                     std::size_t history_bytes);

/// ModelLayer holds its inference drain lock for this scope. The template
/// guard keeps the same task's auxiliary calls (such as IME planning) isolated.
class DialogRecallScope {
  public:
    DialogRecallScope(mira::ModelGateway &, mira::TaskId, std::vector<mira::ContextItem>);
    ~DialogRecallScope();
    DialogRecallScope(const DialogRecallScope &) = delete;
    DialogRecallScope &operator=(const DialogRecallScope &) = delete;

  private:
    mira::ModelGateway *gateway_ = nullptr;
};

} // namespace mirage::integration::detail
