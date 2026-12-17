#include "../support/ipc_io.hpp"

#include <mirage/runtime/ipc/client.hpp>
#include <mirage/runtime/ipc/endpoint.hpp>
#include <mirage/runtime/ipc/framing.hpp>
#include <mirage/runtime/ipc/protocol.hpp>
#include <mirage/runtime/ipc/stream.hpp>

#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

namespace {

namespace ipc = mirage::runtime::ipc;
using mirage::testing::FrameRead;
using mirage::testing::TempDir;

constexpr auto kBudget = std::chrono::seconds{3};

void scenario_user_memory_erasure() {
    const auto disable =
        ipc::decode_request(ipc::encode_request(1, ipc::DisableSocialMemoryRequest{true}));
    MIRAGE_CHECK(disable.ok &&
                 std::holds_alternative<ipc::DisableSocialMemoryRequest>(disable.body));
    MIRAGE_CHECK(
        !ipc::decode_request(ipc::encode_request(1, ipc::DisableSocialMemoryRequest{})).ok);
    MIRAGE_CHECK(
        !ipc::decode_request(
             R"({"v":1,"id":1,"op":"memory.social.disable","confirm":true,"scope":"other"})")
             .ok);
    ipc::Response disabled;
    disabled.id = 1;
    disabled.ok = true;
    disabled.payload = ipc::SocialMemoryDisabled{};
    const auto confirmed = ipc::decode_response(ipc::encode_response(disabled));
    MIRAGE_CHECK(confirmed.ok &&
                 std::holds_alternative<ipc::SocialMemoryDisabled>(confirmed.response.payload));
    const std::string id(32, 'a');
    const auto request =
        ipc::decode_request(ipc::encode_request(1, ipc::ForgetUserMemoryRequest{id, true}));
    const auto *body = std::get_if<ipc::ForgetUserMemoryRequest>(&request.body);
    MIRAGE_CHECK(request.ok && body && body->confirm && body->operation_id == id);
    MIRAGE_CHECK(!ipc::decode_request(ipc::encode_request(1, ipc::ForgetUserMemoryRequest{id})).ok);
    MIRAGE_CHECK(
        !ipc::decode_request(
             ipc::encode_request(1, ipc::ForgetUserMemoryRequest{std::string(32, '0'), true}))
             .ok);
    const auto prefix = R"({"v":1,"id":1,"op":"memory.user.forget","operation_id":")" + id + "\"";
    MIRAGE_CHECK(!ipc::decode_request(prefix + "}").ok);
    MIRAGE_CHECK(!ipc::decode_request(prefix + R"(,"confirm":true,"scope":"other"})").ok);
    for (const bool replayed : {false, true}) {
        ipc::Response response;
        response.id = 1;
        response.ok = true;
        response.payload = ipc::UserMemoryForgotten{id, replayed};
        const auto decoded = ipc::decode_response(ipc::encode_response(response));
        const auto *receipt = std::get_if<ipc::UserMemoryForgotten>(&decoded.response.payload);
        MIRAGE_CHECK(decoded.ok && receipt && receipt->operation_id == id &&
                     receipt->replayed == replayed);
    }
}

void scenario_workflow_learning_status() {
    const auto request =
        ipc::decode_request(ipc::encode_request(1, ipc::WorkflowLearningStatusRequest{}));
    MIRAGE_CHECK(request.ok &&
                 std::holds_alternative<ipc::WorkflowLearningStatusRequest>(request.body));
    for (const bool enabled : {true, false}) {
        ipc::Response response;
        response.id = 1;
        response.ok = true;
        response.payload = enabled ? ipc::WorkflowLearningStatus{true, 100, 1ULL << 20, 65536, 200}
                                   : ipc::WorkflowLearningStatus{};
        const auto decoded = ipc::decode_response(ipc::encode_response(response));
        MIRAGE_CHECK(decoded.ok);
        const auto *status = std::get_if<ipc::WorkflowLearningStatus>(&decoded.response.payload);
        MIRAGE_CHECK(status && status->enabled == enabled &&
                     status->file_bytes == (enabled ? 100U : 0U));
    }
    for (
        const std::string bad :
        {R"({"enabled":true})",
         R"({"enabled":"true","file_bytes":0,"limit_bytes":1048576,"reserve_bytes":0,"peak_admitted_file_bytes":0})",
         R"({"enabled":true,"file_bytes":-1,"limit_bytes":1048576,"reserve_bytes":0,"peak_admitted_file_bytes":0})",
         R"({"enabled":true,"file_bytes":0,"limit_bytes":1048576,"reserve_bytes":1048576,"peak_admitted_file_bytes":0})",
         R"({"enabled":true,"file_bytes":1048577,"limit_bytes":1048576,"reserve_bytes":0,"peak_admitted_file_bytes":0})",
         R"({"enabled":false,"file_bytes":0,"limit_bytes":1048576,"reserve_bytes":0,"peak_admitted_file_bytes":0})",
         R"({"enabled":true,"file_bytes":0.5,"limit_bytes":1048576,"reserve_bytes":0,"peak_admitted_file_bytes":0})",
         R"({"enabled":true,"file_bytes":0,"limit_bytes":1099511627777,"reserve_bytes":0,"peak_admitted_file_bytes":0})",
         R"({"enabled":true,"file_bytes":0,"limit_bytes":1048576,"reserve_bytes":0,"peak_admitted_file_bytes":1048577})"}) {
        MIRAGE_CHECK(
            !ipc::decode_response(R"({"v":1,"id":1,"ok":true,"learning":)" + bad + "}").ok);
    }
}

void scenario_agent_experience_lookup() {
    const std::string turn_id(32, '1');
    const auto request =
        ipc::decode_request(ipc::encode_request(1, ipc::WorkflowLearningStatusRequest{turn_id}));
    const auto *lookup = std::get_if<ipc::WorkflowLearningStatusRequest>(&request.body);
    MIRAGE_CHECK(request.ok && lookup && lookup->experience_turn_id == turn_id);
    MIRAGE_CHECK(
        !ipc::decode_request(ipc::encode_request(1, ipc::WorkflowLearningStatusRequest{"invalid"}))
             .ok);
    ipc::Response response;
    response.id = 1;
    response.ok = true;
    const std::string metadata =
        R"({"type":"mirage.agent.task.v1","outcome":"completed",)"
        R"("turn_id":"11111111111111111111111111111111","session_id":"22222222222222222222222222222222",)"
        R"("task_id":"33333333333333333333333333333333","settlement_event_id":"44444444444444444444444444444444",)"
        R"("goal_digest":"0000000000000000000000000000000000000000000000000000000000000000","model_steps":2,"tool_calls":1})";
    response.payload = ipc::WorkflowLearningStatus{true, 100, 1ULL << 20, 65536, 200, metadata};
    const auto decoded = ipc::decode_response(ipc::encode_response(response));
    const auto *status = std::get_if<ipc::WorkflowLearningStatus>(&decoded.response.payload);
    MIRAGE_CHECK(decoded.ok && status && !status->agent_experience_json.empty());
    std::get<ipc::WorkflowLearningStatus>(response.payload).agent_experience_json =
        R"({"type":"wrong"})";
    MIRAGE_CHECK(!ipc::decode_response(ipc::encode_response(response)).ok);
}

void scenario_workflow_recovery() {
    const std::string run_id(32, '1');
    for (const std::string action : {"start", "status", "cancel", "lesson"}) {
        const auto request = ipc::decode_request(
            ipc::encode_request(1, ipc::WorkflowRecoveryRequest{run_id, action}));
        const auto *body = std::get_if<ipc::WorkflowRecoveryRequest>(&request.body);
        MIRAGE_CHECK(request.ok && body && body->action == action && body->run_id == run_id);
    }
    for (const std::string &id :
         {std::string{}, std::string{"bad"}, std::string(32, '0'), std::string(33, '1')})
        MIRAGE_CHECK(
            !ipc::decode_request(ipc::encode_request(1, ipc::WorkflowRecoveryRequest{id, "start"}))
                 .ok);
    MIRAGE_CHECK(
        !ipc::decode_request(R"({"v":1,"id":1,"op":"workflow.recovery.start","run_id":3})").ok);
    MIRAGE_CHECK(
        !ipc::decode_request(ipc::encode_request(1, ipc::WorkflowRecoveryRequest{run_id, "retry"}))
             .ok);
    ipc::Response response;
    response.ok = true;
    response.id = 1;
    ipc::WorkflowRecoveryStatus status;
    status.run_id = run_id;
    status.action = "status";
    for (const bool settled : {false, true}) {
        status.settled = settled;
        status.ordinal = settled ? 1 : 0;
        status.workflow_id = settled ? std::string(32, '2') : "";
        status.outcome = settled ? "patched-and-resumed" : "";
        response.payload = status;
        const auto decoded = ipc::decode_response(ipc::encode_response(response));
        const auto *value = std::get_if<ipc::WorkflowRecoveryStatus>(&decoded.response.payload);
        MIRAGE_CHECK(decoded.ok && value && value->settled == settled);
    }
    for (unsigned i = 0; i < 11; ++i) {
        auto bad = status;
        if (i == 0)
            bad.ordinal = 2;
        if (i == 1)
            bad.workflow_id = "bad";
        if (i == 2)
            bad.outcome = "success";
        if (i == 3)
            bad.action = "retry";
        if (i == 4)
            bad.action = "start";
        if (i == 5)
            bad.reason_code = std::string(129, 'a');
        if (i == 6)
            bad.decision_digest = "bad";
        if (i == 7)
            bad.patch_id = "bad";
        if (i == 8)
            bad.model_request_id = "bad";
        if (i == 9)
            bad.lesson_id = "unexpected";
        if (i == 10)
            bad.run_id = std::string(32, '0');
        response.payload = bad;
        MIRAGE_CHECK(!ipc::decode_response(ipc::encode_response(response)).ok);
    }
    response.payload = status;
    const auto wire = ipc::encode_response(response);
    for (const std::string broken : {"\"settled\":null", "\"settled\":1", "\"settled\":\"true\""}) {
        auto bad = wire;
        const auto pos = bad.find("\"settled\":true");
        MIRAGE_CHECK(pos != std::string::npos);
        if (pos != std::string::npos)
            bad.replace(pos, 14, broken);
        MIRAGE_CHECK(!ipc::decode_response(bad).ok);
    }
    status = {};
    status.run_id = run_id;
    status.action = "lesson";
    response.payload = status;
    MIRAGE_CHECK(!ipc::decode_response(ipc::encode_response(response)).ok);
    status.lesson_id = "lesson-id";
    status.lesson_digest = std::string(64, 'a');
    response.payload = status;
    MIRAGE_CHECK(ipc::decode_response(ipc::encode_response(response)).ok);
    status = {};
    status.run_id = run_id;
    status.action = "start";
    status.attempt_id = std::string(32, 'a');
    response.payload = status;
    const auto start = ipc::decode_response(ipc::encode_response(response));
    const auto *receipt = std::get_if<ipc::WorkflowRecoveryStatus>(&start.response.payload);
    MIRAGE_CHECK(start.ok && receipt && receipt->attempt_id == status.attempt_id);
    status.action = "status";
    status.settled = true;
    status.ordinal = 2;
    status.workflow_id = std::string(32, '2');
    status.outcome = "deferred-to-host";
    response.payload = status;
    MIRAGE_CHECK(ipc::decode_response(ipc::encode_response(response)).ok);
    status.attempt_id = "bad";
    response.payload = status;
    MIRAGE_CHECK(!ipc::decode_response(ipc::encode_response(response)).ok);
}

// --- framing ----------------------------------------------------------------

void scenario_framing_round_trip() {
    std::string buffer = ipc::make_frame("framing hello");
    MIRAGE_CHECK(buffer.size() == ipc::kFrameHeaderBytes + 13);

    const ipc::FrameExtraction extraction = ipc::try_extract_frame(buffer);
    MIRAGE_CHECK(extraction.status == ipc::FrameExtract::Message);
    MIRAGE_CHECK(extraction.message == "framing hello");
    MIRAGE_CHECK(buffer.empty());
}

void scenario_framing_little_endian_header() {
    const std::string payload(300, 'x');
    const std::string frame = ipc::make_frame(payload);
    MIRAGE_CHECK(frame.size() == 304);
    MIRAGE_CHECK(static_cast<unsigned char>(frame[0]) == 0x2C);
    MIRAGE_CHECK(static_cast<unsigned char>(frame[1]) == 0x01);
    MIRAGE_CHECK(static_cast<unsigned char>(frame[2]) == 0x00);
    MIRAGE_CHECK(static_cast<unsigned char>(frame[3]) == 0x00);
}

void scenario_framing_empty_payload() {
    std::string buffer = ipc::make_frame("");
    const ipc::FrameExtraction extraction = ipc::try_extract_frame(buffer);
    MIRAGE_CHECK(extraction.status == ipc::FrameExtract::Message);
    MIRAGE_CHECK(extraction.message.empty());
    MIRAGE_CHECK(buffer.empty());
}

void scenario_framing_partial_feeds() {
    // One frame delivered in growing chunks: every incomplete prefix is
    // NeedMoreData, the complete stream yields exactly one Message.
    const std::string frame = ipc::make_frame("half-packet-payload");
    std::string buffer;

    buffer.append(frame, 0, 1);
    MIRAGE_CHECK(ipc::try_extract_frame(buffer).status == ipc::FrameExtract::NeedMoreData);
    buffer.append(frame, 1, 2);
    MIRAGE_CHECK(ipc::try_extract_frame(buffer).status == ipc::FrameExtract::NeedMoreData);
    buffer.append(frame, 3, 1);
    MIRAGE_CHECK(ipc::try_extract_frame(buffer).status == ipc::FrameExtract::NeedMoreData);
    // Header complete, payload short by one byte.
    buffer.append(frame, 4, frame.size() - 5);
    MIRAGE_CHECK(ipc::try_extract_frame(buffer).status == ipc::FrameExtract::NeedMoreData);
    buffer.append(frame, frame.size() - 1, 1);

    const ipc::FrameExtraction extraction = ipc::try_extract_frame(buffer);
    MIRAGE_CHECK(extraction.status == ipc::FrameExtract::Message);
    MIRAGE_CHECK(extraction.message == "half-packet-payload");
    MIRAGE_CHECK(buffer.empty());
}

void scenario_framing_two_frames_back_to_back() {
    std::string buffer = ipc::make_frame("first") + ipc::make_frame("second");

    const ipc::FrameExtraction first = ipc::try_extract_frame(buffer);
    MIRAGE_CHECK(first.status == ipc::FrameExtract::Message);
    MIRAGE_CHECK(first.message == "first");

    const ipc::FrameExtraction second = ipc::try_extract_frame(buffer);
    MIRAGE_CHECK(second.status == ipc::FrameExtract::Message);
    MIRAGE_CHECK(second.message == "second");

    MIRAGE_CHECK(buffer.empty());
    MIRAGE_CHECK(ipc::try_extract_frame(buffer).status == ipc::FrameExtract::NeedMoreData);
}

void scenario_framing_oversized_length_rejected() {
    const std::uint32_t oversized = static_cast<std::uint32_t>(ipc::kMaxFrameBytes) + 1;
    std::string buffer;
    buffer.push_back(static_cast<char>(oversized & 0xFFu));
    buffer.push_back(static_cast<char>((oversized >> 8) & 0xFFu));
    buffer.push_back(static_cast<char>((oversized >> 16) & 0xFFu));
    buffer.push_back(static_cast<char>((oversized >> 24) & 0xFFu));

    const ipc::FrameExtraction extraction = ipc::try_extract_frame(buffer);
    MIRAGE_CHECK(extraction.status == ipc::FrameExtract::ProtocolError);
    MIRAGE_CHECK(!extraction.reason.empty());
    MIRAGE_CHECK(extraction.message.empty());
}

void scenario_framing_cap_length_accepted() {
    // Exactly the cap is the largest legitimate payload: NeedMoreData while
    // short, Message once the full million bytes arrived.
    const std::uint32_t declared = static_cast<std::uint32_t>(ipc::kMaxFrameBytes);
    std::string header;
    header.push_back(static_cast<char>(declared & 0xFFu));
    header.push_back(static_cast<char>((declared >> 8) & 0xFFu));
    header.push_back(static_cast<char>((declared >> 16) & 0xFFu));
    header.push_back(static_cast<char>((declared >> 24) & 0xFFu));

    std::string buffer = header;
    MIRAGE_CHECK(ipc::try_extract_frame(buffer).status == ipc::FrameExtract::NeedMoreData);

    const std::string payload(ipc::kMaxFrameBytes, 'p');
    buffer += payload;
    const ipc::FrameExtraction extraction = ipc::try_extract_frame(buffer);
    MIRAGE_CHECK(extraction.status == ipc::FrameExtract::Message);
    MIRAGE_CHECK(extraction.message.size() == ipc::kMaxFrameBytes);
    MIRAGE_CHECK(buffer.empty());
}

// --- protocol: requests -----------------------------------------------------

void scenario_request_round_trips() {
    {
        const std::string payload = ipc::encode_request(7, ipc::HelloRequest{});
        const ipc::RequestDecode decoded = ipc::decode_request(payload);
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.id == 7);
        MIRAGE_CHECK(std::holds_alternative<ipc::HelloRequest>(decoded.body));
    }
    {
        ipc::SubmitTaskRequest request;
        request.goal = "read the file then run a command";
        request.steps.push_back({ipc::StepKind::FilesystemRead, "/tmp/a.txt"});
        request.steps.push_back({ipc::StepKind::ProcessExecute, "printf hi"});
        request.step_timeout = std::chrono::milliseconds{1500};

        const std::string payload = ipc::encode_request(123456789012345ULL, request);
        const ipc::RequestDecode decoded = ipc::decode_request(payload);
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.id == 123456789012345ULL);
        const auto *submit = std::get_if<ipc::SubmitTaskRequest>(&decoded.body);
        MIRAGE_CHECK(submit != nullptr);
        if (submit != nullptr) {
            MIRAGE_CHECK(submit->goal == "read the file then run a command");
            MIRAGE_CHECK(submit->steps.size() == 2);
            if (submit->steps.size() == 2) {
                MIRAGE_CHECK(submit->steps[0].kind == ipc::StepKind::FilesystemRead);
                MIRAGE_CHECK(submit->steps[0].argument == "/tmp/a.txt");
                MIRAGE_CHECK(submit->steps[1].kind == ipc::StepKind::ProcessExecute);
                MIRAGE_CHECK(submit->steps[1].argument == "printf hi");
            }
            MIRAGE_CHECK(submit->step_timeout.has_value());
            if (submit->step_timeout.has_value()) {
                MIRAGE_CHECK(submit->step_timeout->count() == 1500);
            }
        }
    }
    {
        const std::string payload = ipc::encode_request(3, ipc::ListTasksRequest{});
        const ipc::RequestDecode decoded = ipc::decode_request(payload);
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.id == 3);
        MIRAGE_CHECK(std::holds_alternative<ipc::ListTasksRequest>(decoded.body));
    }
    {
        const std::string payload = ipc::encode_request(9, ipc::InspectTaskRequest{"task-42"});
        const ipc::RequestDecode decoded = ipc::decode_request(payload);
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.id == 9);
        const auto *inspect = std::get_if<ipc::InspectTaskRequest>(&decoded.body);
        MIRAGE_CHECK(inspect != nullptr);
        if (inspect != nullptr) {
            MIRAGE_CHECK(inspect->task_id == "task-42");
        }
    }
    {
        const std::string payload = ipc::encode_request(0, ipc::ShutdownRequest{});
        const ipc::RequestDecode decoded = ipc::decode_request(payload);
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.id == 0);
        MIRAGE_CHECK(std::holds_alternative<ipc::ShutdownRequest>(decoded.body));
    }
    // M1-05: task.cancel round trip.
    {
        const std::string payload = ipc::encode_request(14, ipc::CancelTaskRequest{"task-abc"});
        MIRAGE_CHECK(payload.find("task.cancel") != std::string::npos);
        const ipc::RequestDecode decoded = ipc::decode_request(payload);
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.id == 14);
        const auto *cancel = std::get_if<ipc::CancelTaskRequest>(&decoded.body);
        MIRAGE_CHECK(cancel != nullptr);
        if (cancel != nullptr) {
            MIRAGE_CHECK(cancel->task_id == "task-abc");
        }
    }
    // An absent steps array is a legitimate task.submit with no scripted work.
    {
        const ipc::RequestDecode decoded = ipc::decode_request(
            R"({"v":1,"id":11,"op":"task.submit","goal":"control-plane only"})");
        MIRAGE_CHECK(decoded.ok);
        const auto *submit = std::get_if<ipc::SubmitTaskRequest>(&decoded.body);
        MIRAGE_CHECK(submit != nullptr);
        if (submit != nullptr) {
            MIRAGE_CHECK(submit->steps.empty());
            MIRAGE_CHECK(!submit->step_timeout.has_value());
        }
    }
    {
        // An empty goal is a semantic rejection made by the service layer
        // (invalid_argument), not a decode failure: the payload is
        // well-formed as long as 'goal' is a string.
        const ipc::RequestDecode decoded =
            ipc::decode_request(R"({"v":1,"id":12,"op":"task.submit","goal":""})");
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.id == 12);
        const auto *submit = std::get_if<ipc::SubmitTaskRequest>(&decoded.body);
        MIRAGE_CHECK(submit != nullptr);
        if (submit != nullptr) {
            MIRAGE_CHECK(submit->goal.empty());
        }
    }
}

void scenario_request_rejects_malformed_payloads() {
    const char *invalid_payloads[] = {
        "",
        "not json",
        "7",
        "[]",
        R"({"v":2,"id":1,"op":"hello"})",                              // version
        R"({"id":1,"op":"hello"})",                                    // missing v
        R"({"v":1,"op":"hello"})",                                     // missing id
        R"({"v":1,"id":-1,"op":"hello"})",                             // negative id
        R"({"v":1,"id":5})",                                           // missing op
        R"({"v":1,"id":5,"op":"nope"})",                               // unknown op
        R"({"v":1,"id":5,"op":"task.submit"})",                        // missing goal
        R"({"v":1,"id":5,"op":"task.submit","goal":3})",               // goal type
        R"({"v":1,"id":5,"op":"task.submit","goal":"g","steps":{}})",  // not array
        R"({"v":1,"id":5,"op":"task.submit","goal":"g","steps":[3]})", // element
        R"({"v":1,"id":5,"op":"task.submit","goal":"g","steps":[{"arg":"a"}]})",
        R"({"v":1,"id":5,"op":"task.submit","goal":"g","steps":[{"op":"window.click","arg":"a"}]})",
        R"({"v":1,"id":5,"op":"task.submit","goal":"g","steps":[{"op":"filesystem.read"}]})",
        R"({"v":1,"id":5,"op":"task.submit","goal":"g","steps":[{"op":"filesystem.read","arg":""}]})",
        R"({"v":1,"id":5,"op":"task.submit","goal":"g","step_timeout_ms":0})",
        R"({"v":1,"id":5,"op":"task.submit","goal":"g","step_timeout_ms":-100})",
        R"({"v":1,"id":5,"op":"task.inspect"})", // missing id
        R"({"v":1,"id":5,"op":"task.inspect","task_id":""})",
        R"({"v":1,"id":5,"op":"task.cancel"})",              // missing task_id
        R"({"v":1,"id":5,"op":"task.cancel","task_id":""})", // empty task_id
        R"({"v":1,"id":5,"op":"task.cancel","task_id":7})",  // task_id type
    };
    for (const char *payload : invalid_payloads) {
        const ipc::RequestDecode decoded = ipc::decode_request(payload);
        MIRAGE_CHECK(!decoded.ok);
        MIRAGE_CHECK(!decoded.error.empty());
    }
}

// --- protocol: responses ----------------------------------------------------

void scenario_response_round_trips() {
    {
        ipc::Response response;
        response.ok = true;
        response.id = 4;
        response.payload = ipc::ServiceIdentity{
            "mirage-runtime", "0.5.0",      "1.2.3",      "Running",    1,
            std::nullopt,     std::nullopt, std::nullopt, std::nullopt, std::nullopt,
            std::nullopt,     std::nullopt};
        const ipc::ResponseDecode decoded = ipc::decode_response(ipc::encode_response(response));
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.response.id == 4);
        MIRAGE_CHECK(decoded.response.ok);
        const auto *identity = std::get_if<ipc::ServiceIdentity>(&decoded.response.payload);
        MIRAGE_CHECK(identity != nullptr);
        if (identity != nullptr) {
            MIRAGE_CHECK(identity->name == "mirage-runtime");
            MIRAGE_CHECK(identity->mirage_version == "0.5.0");
            MIRAGE_CHECK(identity->mira_core_version == "1.2.3");
            MIRAGE_CHECK(identity->host_status == "Running");
            MIRAGE_CHECK(identity->protocol == 1);
        }
    }
    {
        ipc::Response response;
        response.ok = true;
        response.id = 5;
        response.payload = [] {
            ipc::TaskSubmitted value;
            value.task_id = "abc123";
            return value;
        }();
        const ipc::ResponseDecode decoded = ipc::decode_response(ipc::encode_response(response));
        MIRAGE_CHECK(decoded.ok);
        const auto *submitted = std::get_if<ipc::TaskSubmitted>(&decoded.response.payload);
        MIRAGE_CHECK(submitted != nullptr);
        if (submitted != nullptr) {
            MIRAGE_CHECK(submitted->task_id == "abc123");
        }
    }
    {
        ipc::Response response;
        response.ok = true;
        response.id = 6;
        response.payload = ipc::TaskList{{
            {"id-one", "goal one", "Active"},
            {"id-two", "goal two", "Completed"},
        }};
        const ipc::ResponseDecode decoded = ipc::decode_response(ipc::encode_response(response));
        MIRAGE_CHECK(decoded.ok);
        const auto *list = std::get_if<ipc::TaskList>(&decoded.response.payload);
        MIRAGE_CHECK(list != nullptr);
        if (list != nullptr) {
            MIRAGE_CHECK(list->tasks.size() == 2);
            if (list->tasks.size() == 2) {
                MIRAGE_CHECK(list->tasks[0].id == "id-one");
                MIRAGE_CHECK(list->tasks[0].goal == "goal one");
                MIRAGE_CHECK(list->tasks[0].progress == "Active");
                MIRAGE_CHECK(list->tasks[1].id == "id-two");
                MIRAGE_CHECK(list->tasks[1].progress == "Completed");
            }
        }
    }
    {
        // Terminal inspect: success present, full step views.
        ipc::Response response;
        response.ok = true;
        response.id = 8;
        ipc::InspectTask inspect;
        inspect.id = "task-1";
        inspect.goal = "do the thing";
        inspect.progress = "Completed";
        inspect.has_success = true;
        inspect.success = true;
        inspect.steps.push_back(ipc::StepView{0, "filesystem.read", "ok",
                                              "aa11bb11aa11bb11aa11bb11aa11bb11", "allowed", true,
                                              -1, "file content", false, ""});
        ipc::StepView executed{1,           "process.execute",
                               "ok",        "cc22dd22cc22dd22cc22dd22cc22dd22",
                               "confirmed", true,
                               0,           "shell output",
                               true,        ""};
        inspect.steps.push_back(executed);
        response.payload = std::move(inspect);

        const ipc::ResponseDecode decoded = ipc::decode_response(ipc::encode_response(response));
        MIRAGE_CHECK(decoded.ok);
        const auto *view = std::get_if<ipc::InspectTask>(&decoded.response.payload);
        MIRAGE_CHECK(view != nullptr);
        if (view != nullptr) {
            MIRAGE_CHECK(view->id == "task-1");
            MIRAGE_CHECK(view->goal == "do the thing");
            MIRAGE_CHECK(view->progress == "Completed");
            MIRAGE_CHECK(view->has_success);
            MIRAGE_CHECK(view->success);
            MIRAGE_CHECK(view->steps.size() == 2);
            if (view->steps.size() == 2) {
                MIRAGE_CHECK(view->steps[0].index == 0);
                MIRAGE_CHECK(view->steps[0].kind == "filesystem.read");
                MIRAGE_CHECK(view->steps[0].status == "ok");
                MIRAGE_CHECK(view->steps[0].operation_id == "aa11bb11aa11bb11aa11bb11aa11bb11");
                MIRAGE_CHECK(view->steps[0].permission == "allowed");
                MIRAGE_CHECK(view->steps[0].ok);
                MIRAGE_CHECK(view->steps[0].exit_code == -1);
                MIRAGE_CHECK(view->steps[0].result == "file content");
                MIRAGE_CHECK(!view->steps[0].result_truncated);
                MIRAGE_CHECK(view->steps[1].kind == "process.execute");
                MIRAGE_CHECK(view->steps[1].permission == "confirmed");
                MIRAGE_CHECK(view->steps[1].exit_code == 0);
                MIRAGE_CHECK(view->steps[1].result_truncated);
            }
        }
    }
    {
        // Pending inspect: has_success false must survive the round trip
        // (the encoder omits the member; the decoder reports it absent).
        ipc::Response response;
        response.ok = true;
        response.id = 12;
        ipc::InspectTask inspect;
        inspect.id = "task-2";
        inspect.goal = "still running";
        inspect.progress = "Active";
        inspect.steps.push_back(
            ipc::StepView{0, "filesystem.read", "running", "", "", false, -1, "", false, ""});
        response.payload = std::move(inspect);

        const ipc::ResponseDecode decoded = ipc::decode_response(ipc::encode_response(response));
        MIRAGE_CHECK(decoded.ok);
        const auto *view = std::get_if<ipc::InspectTask>(&decoded.response.payload);
        MIRAGE_CHECK(view != nullptr);
        if (view != nullptr) {
            MIRAGE_CHECK(view->progress == "Active");
            MIRAGE_CHECK(!view->has_success);
            MIRAGE_CHECK(!view->success);
            MIRAGE_CHECK(view->steps.size() == 1);
            if (!view->steps.empty()) {
                MIRAGE_CHECK(view->steps[0].status == "running");
                MIRAGE_CHECK(view->steps[0].operation_id.empty());
                // A step the gate has not judged yet reports no permission
                // outcome, and the member survives the round trip as empty.
                MIRAGE_CHECK(view->steps[0].permission.empty());
            }
        }
    }
    {
        // M1-05 task.cancel acknowledgement: nested task_cancelled object.
        ipc::Response response;
        response.ok = true;
        response.id = 31;
        response.payload = ipc::TaskCancelled{"task-abc", "Cancelling"};
        const std::string wire = ipc::encode_response(response);
        MIRAGE_CHECK(wire.find("\"task_cancelled\"") != std::string::npos);
        MIRAGE_CHECK(wire.find("\"task_id\":\"task-abc\"") != std::string::npos);
        MIRAGE_CHECK(wire.find("\"progress\":\"Cancelling\"") != std::string::npos);

        const ipc::ResponseDecode decoded = ipc::decode_response(wire);
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.response.id == 31);
        MIRAGE_CHECK(decoded.response.ok);
        const auto *cancelled = std::get_if<ipc::TaskCancelled>(&decoded.response.payload);
        MIRAGE_CHECK(cancelled != nullptr);
        if (cancelled != nullptr) {
            MIRAGE_CHECK(cancelled->task_id == "task-abc");
            MIRAGE_CHECK(cancelled->progress == "Cancelling");
        }
    }
    {
        // Shutdown acknowledgement: an ok envelope without payload members.
        ipc::Response response;
        response.ok = true;
        response.id = 21;
        response.payload = ipc::ShutdownAccepted{};
        const ipc::ResponseDecode decoded = ipc::decode_response(ipc::encode_response(response));
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.response.id == 21);
        MIRAGE_CHECK(std::holds_alternative<ipc::ShutdownAccepted>(decoded.response.payload));
    }
    {
        // Wire-level failure responses keep code and message stable.
        ipc::Response response;
        response.ok = false;
        response.id = 77;
        response.error = ipc::IpcError{"not_found", "unknown task id"};
        const ipc::ResponseDecode decoded = ipc::decode_response(ipc::encode_response(response));
        MIRAGE_CHECK(decoded.ok); // the frame itself decodes fine
        MIRAGE_CHECK(!decoded.response.ok);
        MIRAGE_CHECK(decoded.response.id == 77);
        MIRAGE_CHECK(decoded.response.error.code == "not_found");
        MIRAGE_CHECK(decoded.response.error.message == "unknown task id");
    }
}

void scenario_response_rejects_malformed_payloads() {
    const char *invalid_payloads[] = {
        "",
        "garbage",
        R"({"id":1,"ok":true})",                                    // missing v
        R"({"v":2,"id":1,"ok":true})",                              // version
        R"({"v":1,"ok":true})",                                     // missing id
        R"({"v":1,"id":-2,"ok":true})",                             // negative id
        R"({"v":1,"id":1})",                                        // missing ok
        R"({"v":1,"id":1,"ok":1})",                                 // ok type
        R"({"v":1,"id":1,"ok":false})",                             // no error
        R"({"v":1,"id":1,"ok":false,"error":{}})",                  // no code
        R"({"v":1,"id":1,"ok":false,"error":{"code":"x"}})",        // no message
        R"({"v":1,"id":1,"ok":true,"task_id":""})",                 // empty id
        R"({"v":1,"id":1,"ok":true,"service":"s"})",                // partial hello
        R"({"v":1,"id":1,"ok":true,"tasks":{}})",                   // list not array
        R"({"v":1,"id":1,"ok":true,"tasks":[{}]})",                 // entry members
        R"({"v":1,"id":1,"ok":true,"task":{"id":"i","goal":"g"}})", // no progress
        R"({"v":1,"id":1,"ok":true,"task":{"id":"i","goal":"g","progress":"Active","success":"yes"}})",
        R"({"v":1,"id":1,"ok":true,"task_cancelled":"cancelling"})",                 // not object
        R"({"v":1,"id":1,"ok":true,"task_cancelled":{}})",                           // no members
        R"({"v":1,"id":1,"ok":true,"task_cancelled":{"task_id":""}})",               // empty id
        R"({"v":1,"id":1,"ok":true,"task_cancelled":{"task_id":"t"}})",              // no progress
        R"({"v":1,"id":1,"ok":true,"task_cancelled":{"progress":"Cancelling"}})",    // no task_id
        R"({"v":1,"id":1,"ok":true,"task_cancelled":{"task_id":"t","progress":3}})", // type
    };
    for (const char *payload : invalid_payloads) {
        const ipc::ResponseDecode decoded = ipc::decode_response(payload);
        MIRAGE_CHECK(!decoded.ok);
        MIRAGE_CHECK(!decoded.error.empty());
    }
}

// --- protocol: workflow face (DEC-023) ---------------------------------------

void scenario_workflow_requests_round_trip() {
    // Bare ops.
    for (const ipc::Request &request :
         std::vector<ipc::Request>{ipc::WorkflowListRequest{}, ipc::WorkflowAtomCatalogRequest{},
                                   ipc::WorkflowRunsRequest{}}) {
        const std::string payload = ipc::encode_request(30, request);
        const ipc::RequestDecode decoded = ipc::decode_request(payload);
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.id == 30);
        MIRAGE_CHECK(decoded.body.index() == request.index());
    }
    // Save carries the definition object; decode canonicalizes it.
    {
        ipc::WorkflowSaveRequest save;
        save.definition_json = R"({"a":1})";
        const std::string payload = ipc::encode_request(31, save);
        MIRAGE_CHECK(payload.find("\"definition\":{\"a\":1}") != std::string::npos);
        const ipc::RequestDecode decoded = ipc::decode_request(payload);
        MIRAGE_CHECK(decoded.ok);
        const auto *decoded_save = std::get_if<ipc::WorkflowSaveRequest>(&decoded.body);
        MIRAGE_CHECK(decoded_save != nullptr);
        if (decoded_save != nullptr) {
            MIRAGE_CHECK(decoded_save->definition_json == R"({"a":1})");
        }
    }
    // Publish round-trips like save.
    {
        ipc::WorkflowPublishRequest publish;
        publish.definition_json = R"({"b":2})";
        const ipc::RequestDecode decoded = ipc::decode_request(ipc::encode_request(32, publish));
        MIRAGE_CHECK(decoded.ok);
        const auto *decoded_publish = std::get_if<ipc::WorkflowPublishRequest>(&decoded.body);
        MIRAGE_CHECK(decoded_publish != nullptr);
        if (decoded_publish != nullptr) {
            MIRAGE_CHECK(decoded_publish->definition_json == R"({"b":2})");
        }
    }
    // Delete.
    {
        const ipc::RequestDecode decoded =
            ipc::decode_request(ipc::encode_request(33, ipc::WorkflowDeleteRequest{"wf-1"}));
        MIRAGE_CHECK(decoded.ok);
        const auto *remove = std::get_if<ipc::WorkflowDeleteRequest>(&decoded.body);
        MIRAGE_CHECK(remove != nullptr);
        if (remove != nullptr) {
            MIRAGE_CHECK(remove->workflow_id == "wf-1");
        }
    }
    // Run: every optional member engaged on the wire comes back engaged.
    {
        ipc::WorkflowRunRequest run;
        run.workflow_id = "wf-2";
        run.digest = "d1";
        run.parameters_json = R"({"city":"tokyo"})";
        run.policy = "interactive";
        const ipc::RequestDecode decoded = ipc::decode_request(ipc::encode_request(34, run));
        MIRAGE_CHECK(decoded.ok);
        const auto *decoded_run = std::get_if<ipc::WorkflowRunRequest>(&decoded.body);
        MIRAGE_CHECK(decoded_run != nullptr);
        if (decoded_run != nullptr) {
            MIRAGE_CHECK(decoded_run->workflow_id == "wf-2");
            MIRAGE_CHECK(decoded_run->digest == "d1");
            MIRAGE_CHECK(decoded_run->parameters_json == R"({"city":"tokyo"})");
            MIRAGE_CHECK(decoded_run->policy == "interactive");
        }
    }
    // Run with every optional member absent stays absent after decode.
    {
        ipc::WorkflowRunRequest head_run;
        head_run.workflow_id = "wf-3";
        const ipc::RequestDecode decoded = ipc::decode_request(ipc::encode_request(35, head_run));
        MIRAGE_CHECK(decoded.ok);
        const auto *decoded_run = std::get_if<ipc::WorkflowRunRequest>(&decoded.body);
        MIRAGE_CHECK(decoded_run != nullptr);
        if (decoded_run != nullptr) {
            MIRAGE_CHECK(decoded_run->digest.empty());
            MIRAGE_CHECK(decoded_run->parameters_json.empty());
            MIRAGE_CHECK(decoded_run->policy.empty());
        }
    }
    // Cancel.
    {
        const ipc::RequestDecode decoded =
            ipc::decode_request(ipc::encode_request(36, ipc::WorkflowCancelRunRequest{"run-9"}));
        MIRAGE_CHECK(decoded.ok);
        const auto *cancel = std::get_if<ipc::WorkflowCancelRunRequest>(&decoded.body);
        MIRAGE_CHECK(cancel != nullptr);
        if (cancel != nullptr) {
            MIRAGE_CHECK(cancel->run_id == "run-9");
        }
    }
}

void scenario_workflow_experience_budgets() {
    ipc::CompileWorkflowExperienceRequest request{
        std::string(32, '1'), std::string(32, '2'),
        std::string(ipc::kWorkflowExperienceMetadataBytes, 'n'), ""};
    MIRAGE_CHECK(ipc::decode_request(ipc::encode_request(90, request)).ok);
    request.name.push_back('x');
    MIRAGE_CHECK(!ipc::decode_request(ipc::encode_request(90, request)).ok);
    request.name = "candidate";
    request.summary.assign(ipc::kWorkflowExperienceMetadataBytes, 's');
    MIRAGE_CHECK(ipc::decode_request(ipc::encode_request(90, request)).ok);
    request.summary.push_back('x');
    MIRAGE_CHECK(!ipc::decode_request(ipc::encode_request(90, request)).ok);

    ipc::WorkflowExperienceDraft draft{
        std::string(32, '1'),
        std::string(32, '3'),
        std::string(64, 'a'),
        std::string(32, '2'),
        std::string(64, 'b'),
        "{\"data\":\"" + std::string(ipc::kWorkflowExperienceDefinitionBytes - 11, 'x') + "\"}"};
    ipc::Response response;
    response.id = 90;
    response.ok = true;
    response.payload = draft;
    MIRAGE_CHECK(ipc::decode_response(ipc::encode_response(response)).ok);
    // The complete review archive has its own budget, including envelope
    // extensions. Preserve the exact boundary and reject one extra byte.
    auto archive = ipc::encode_response(response);
    archive.pop_back();
    archive += ",\"padding\":\"";
    archive.append(ipc::kWorkflowExperienceArchiveBytes - archive.size() - 2, 'x');
    archive += "\"}";
    MIRAGE_CHECK(archive.size() == ipc::kWorkflowExperienceArchiveBytes);
    MIRAGE_CHECK(
        ipc::decode_request(ipc::encode_request(91, ipc::ImportWorkflowExperienceRequest{archive}))
            .ok);
    archive.insert(archive.size() - 2, "x");
    MIRAGE_CHECK(
        !ipc::decode_request(ipc::encode_request(91, ipc::ImportWorkflowExperienceRequest{archive}))
             .ok);
    draft.definition_json.insert(draft.definition_json.size() - 2, "x");
    response.payload = draft;
    MIRAGE_CHECK(!ipc::decode_response(ipc::encode_response(response)).ok);
    draft.definition_json = "{}";
    draft.sources = {{draft.source_run_id, draft.source_workflow_id, draft.source_digest},
                     {std::string(32, '4'), draft.source_workflow_id, draft.source_digest}};
    const std::string prefix =
        R"([{"name":"value","step_index":0,"pointer":"/path","provenance":"structural","observed_values":[")";
    const std::string suffix = R"(","b"]}])";
    draft.parameter_candidates_json =
        prefix +
        std::string(ipc::kWorkflowExperienceReviewBytes - prefix.size() - suffix.size(), 'x') +
        suffix;
    response.payload = draft;
    MIRAGE_CHECK(ipc::decode_response(ipc::encode_response(response)).ok);
    draft.parameter_candidates_json =
        prefix +
        std::string(ipc::kWorkflowExperienceReviewBytes - prefix.size() - suffix.size() + 1, 'x') +
        suffix;
    response.payload = draft;
    MIRAGE_CHECK(!ipc::decode_response(ipc::encode_response(response)).ok);
    draft.parameter_candidates_json = "[]";
    response.payload = draft;
    MIRAGE_CHECK(ipc::decode_response(ipc::encode_response(response)).ok);
    draft.sources.clear();
    response.payload = draft;
    MIRAGE_CHECK(!ipc::decode_response(ipc::encode_response(response)).ok);
    // An experience envelope must not degrade to a library read response.
    MIRAGE_CHECK(
        !ipc::decode_response(
             R"({"v":1,"id":90,"ok":true,"experience":null,"workflow_id":"other","digest":"other","definition":{}})")
             .ok);
}

void scenario_workflow_requests_reject_malformed_payloads() {
    const char *invalid_payloads[] = {
        R"({"v":1,"id":5,"op":"workflow.save"})",
        R"({"v":1,"id":5,"op":"workflow.save","definition":3})",
        R"({"v":1,"id":5,"op":"workflow.publish"})",
        R"({"v":1,"id":5,"op":"workflow.publish","definition":[]})",
        R"({"v":1,"id":5,"op":"workflow.delete"})",
        R"({"v":1,"id":5,"op":"workflow.delete","workflow_id":""})",
        R"({"v":1,"id":5,"op":"workflow.run"})",
        R"({"v":1,"id":5,"op":"workflow.run","workflow_id":""})",
        R"({"v":1,"id":5,"op":"workflow.run","workflow_id":"w","digest":""})",
        R"({"v":1,"id":5,"op":"workflow.run","workflow_id":"w","parameters":3})",
        R"({"v":1,"id":5,"op":"workflow.run","workflow_id":"w","policy":"yolo"})",
        R"({"v":1,"id":5,"op":"workflow.cancel"})",
        R"({"v":1,"id":5,"op":"workflow.cancel","run_id":""})",
    };
    for (const char *payload : invalid_payloads) {
        const ipc::RequestDecode decoded = ipc::decode_request(payload);
        MIRAGE_CHECK(!decoded.ok);
        MIRAGE_CHECK(!decoded.error.empty());
    }
}

void scenario_workflow_responses_round_trip() {
    // WorkflowList.
    {
        ipc::WorkflowList list;
        ipc::WorkflowSummary summary;
        summary.workflow_id = "wf-1";
        summary.name = "demo";
        summary.head_digest = "d1";
        summary.validation = "dry_run_passed";
        summary.runnable = true;
        summary.updated_at_ms = 1758840001000;
        list.workflows.push_back(summary);
        const ipc::Response response{true, 40, list, {}};
        const ipc::ResponseDecode decoded = ipc::decode_response(ipc::encode_response(response));
        MIRAGE_CHECK(decoded.ok);
        const auto *back = std::get_if<ipc::WorkflowList>(&decoded.response.payload);
        MIRAGE_CHECK(back != nullptr);
        if (back != nullptr) {
            MIRAGE_CHECK(back->workflows.size() == 1);
            if (back->workflows.size() == 1) {
                MIRAGE_CHECK(back->workflows[0].workflow_id == "wf-1");
                MIRAGE_CHECK(back->workflows[0].name == "demo");
                MIRAGE_CHECK(back->workflows[0].head_digest == "d1");
                MIRAGE_CHECK(back->workflows[0].validation == "dry_run_passed");
                MIRAGE_CHECK(back->workflows[0].runnable);
                MIRAGE_CHECK(back->workflows[0].updated_at_ms == 1758840001000);
            }
        }
    }
    // Saved / published / deleted.
    {
        const ipc::ResponseDecode decoded = ipc::decode_response(
            ipc::encode_response(ipc::Response{true, 41, ipc::WorkflowSaved{"wf-1", "d1"}, {}}));
        MIRAGE_CHECK(decoded.ok);
        const auto *saved = std::get_if<ipc::WorkflowSaved>(&decoded.response.payload);
        MIRAGE_CHECK(saved != nullptr);
        if (saved != nullptr) {
            MIRAGE_CHECK(saved->workflow_id == "wf-1");
            MIRAGE_CHECK(saved->digest == "d1");
        }
    }
    {
        const ipc::ResponseDecode decoded = ipc::decode_response(ipc::encode_response(
            ipc::Response{true, 42, ipc::WorkflowPublished{"wf-1", "d2", "r1", true}, {}}));
        MIRAGE_CHECK(decoded.ok);
        const auto *published = std::get_if<ipc::WorkflowPublished>(&decoded.response.payload);
        MIRAGE_CHECK(published != nullptr);
        if (published != nullptr) {
            MIRAGE_CHECK(published->digest == "d2");
            MIRAGE_CHECK(published->dry_run_id == "r1");
            MIRAGE_CHECK(published->idempotent);
        }
    }
    {
        const ipc::ResponseDecode decoded = ipc::decode_response(
            ipc::encode_response(ipc::Response{true, 43, ipc::WorkflowDeleted{"wf-1"}, {}}));
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(std::holds_alternative<ipc::WorkflowDeleted>(decoded.response.payload));
    }
    // Atom catalog with a schema object member.
    {
        ipc::WorkflowAtomCatalog catalog;
        ipc::ExposedTool tool;
        tool.wire_name = "filesystem.read";
        tool.version = "1.0.0";
        tool.description = "read a text file";
        tool.has_side_effects = false;
        tool.parameters_schema_json = R"({"type":"object"})";
        catalog.tools.push_back(tool);
        const ipc::ResponseDecode decoded =
            ipc::decode_response(ipc::encode_response(ipc::Response{true, 44, catalog, {}}));
        MIRAGE_CHECK(decoded.ok);
        const auto *back = std::get_if<ipc::WorkflowAtomCatalog>(&decoded.response.payload);
        MIRAGE_CHECK(back != nullptr);
        if (back != nullptr) {
            MIRAGE_CHECK(!back->safe_workflow_editor && !back->durable_catalog);
            MIRAGE_CHECK(back->tools.size() == 1);
            if (back->tools.size() == 1) {
                MIRAGE_CHECK(back->tools[0].wire_name == "filesystem.read");
                MIRAGE_CHECK(back->tools[0].parameters_schema_json == R"({"type":"object"})");
            }
        }
        catalog.safe_workflow_editor = true;
        catalog.durable_catalog = true;
        const auto durable =
            ipc::decode_response(ipc::encode_response(ipc::Response{true, 44, catalog, {}}));
        MIRAGE_CHECK(durable.ok &&
                     std::get<ipc::WorkflowAtomCatalog>(durable.response.payload).durable_catalog);
    }
    // Run list / started / cancelled.
    {
        ipc::WorkflowRunList list;
        list.runs.push_back(ipc::WorkflowRunSummary{"run-1", "wf-1", "running", 1, 1758840003000});
        const ipc::ResponseDecode decoded =
            ipc::decode_response(ipc::encode_response(ipc::Response{true, 45, list, {}}));
        MIRAGE_CHECK(decoded.ok);
        const auto *back = std::get_if<ipc::WorkflowRunList>(&decoded.response.payload);
        MIRAGE_CHECK(back != nullptr);
        if (back != nullptr && back->runs.size() == 1) {
            MIRAGE_CHECK(back->runs[0].state == "running");
            MIRAGE_CHECK(back->runs[0].run_epoch == 1);
        }
    }
    {
        const ipc::ResponseDecode decoded = ipc::decode_response(
            ipc::encode_response(ipc::Response{true, 46, ipc::WorkflowRunStarted{"run-1"}, {}}));
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(std::holds_alternative<ipc::WorkflowRunStarted>(decoded.response.payload));
    }
    {
        const ipc::ResponseDecode decoded = ipc::decode_response(ipc::encode_response(
            ipc::Response{true, 47, ipc::WorkflowRunCancelled{"run-1", "cancelled"}, {}}));
        MIRAGE_CHECK(decoded.ok);
        const auto *cancelled = std::get_if<ipc::WorkflowRunCancelled>(&decoded.response.payload);
        MIRAGE_CHECK(cancelled != nullptr);
        if (cancelled != nullptr) {
            MIRAGE_CHECK(cancelled->state == "cancelled");
        }
    }
    // The started and cancelled envelopes share the run_id discriminator;
    // "state" flips the branch — decode both shapes explicitly.
    {
        const ipc::ResponseDecode started =
            ipc::decode_response(R"({"v":1,"id":48,"ok":true,"run_id":"run-1"})");
        MIRAGE_CHECK(started.ok);
        MIRAGE_CHECK(std::holds_alternative<ipc::WorkflowRunStarted>(started.response.payload));
        const ipc::ResponseDecode cancelled = ipc::decode_response(
            R"({"v":1,"id":48,"ok":true,"run_id":"run-1","state":"cancelled"})");
        MIRAGE_CHECK(cancelled.ok);
        MIRAGE_CHECK(std::holds_alternative<ipc::WorkflowRunCancelled>(cancelled.response.payload));
    }
    // The published envelope must not be mistaken for the saved one (both
    // carry workflow_id + digest; dry_run_id decides).
    {
        const ipc::ResponseDecode decoded = ipc::decode_response(
            R"({"v":1,"id":49,"ok":true,"workflow_id":"wf-1","digest":"d2","dry_run_id":"r1","idempotent":true})");
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(std::holds_alternative<ipc::WorkflowPublished>(decoded.response.payload));
    }
}

void scenario_workflow_responses_reject_malformed_payloads() {
    const char *invalid_payloads[] = {
        R"({"v":1,"id":1,"ok":true,"workflows":{}})",
        R"({"v":1,"id":1,"ok":true,"workflows":[{}]})",
        R"({"v":1,"id":1,"ok":true,"workflows":[{"workflow_id":"w","name":"n","head_digest":"d","validation":"maybe","runnable":false,"updated_at_ms":0}]})",
        R"({"v":1,"id":1,"ok":true,"runs":[{"run_id":"r","workflow_id":"w","state":"zombie","run_epoch":1,"created_at_ms":0}]})",
        R"({"v":1,"id":1,"ok":true,"tools":[{"wire_name":"t","version":"1.0.0","description":"d","has_side_effects":false}]})",
        R"({"v":1,"id":1,"ok":true,"digest":"d1"})",          // saved without workflow_id
        R"({"v":1,"id":1,"ok":true,"run_id":""})",            // empty run id
        R"({"v":1,"id":1,"ok":true,"run_id":"r","state":3})", // state type
        R"({"v":1,"id":1,"ok":true,"dry_run_id":"r1","workflow_id":"w","digest":"d"})", // no
                                                                                        // idempotent
    };
    for (const char *payload : invalid_payloads) {
        const ipc::ResponseDecode decoded = ipc::decode_response(payload);
        MIRAGE_CHECK(!decoded.ok);
        MIRAGE_CHECK(!decoded.error.empty());
    }
}

void scenario_workflow_run_updated_event_round_trip() {
    {
        ipc::WorkflowRunUpdatedEvent event;
        event.run_id = "run-1";
        event.workflow_id = "wf-1";
        event.state = "running";
        event.run_epoch = 0;
        const std::string payload = ipc::encode_event(ipc::Event{11, event});
        MIRAGE_CHECK(payload.find("workflow.run_updated") != std::string::npos);
        MIRAGE_CHECK(payload.find("summary") == std::string::npos);
        const ipc::EventDecode decoded = ipc::decode_event(payload);
        MIRAGE_CHECK(decoded.ok);
        const auto *back = std::get_if<ipc::WorkflowRunUpdatedEvent>(&decoded.event.payload);
        MIRAGE_CHECK(back != nullptr);
        if (back != nullptr) {
            MIRAGE_CHECK(back->run_id == "run-1");
            MIRAGE_CHECK(back->state == "running");
            MIRAGE_CHECK(back->run_epoch == 0);
            MIRAGE_CHECK(!back->summary.has_value());
        }
    }
    {
        ipc::WorkflowRunUpdatedEvent event;
        event.run_id = "run-1";
        event.workflow_id = "wf-1";
        event.state = "failed";
        event.run_epoch = 4;
        event.summary = "step budget exhausted";
        const ipc::EventDecode decoded =
            ipc::decode_event(ipc::encode_event(ipc::Event{12, event}));
        MIRAGE_CHECK(decoded.ok);
        const auto *back = std::get_if<ipc::WorkflowRunUpdatedEvent>(&decoded.event.payload);
        MIRAGE_CHECK(back != nullptr);
        if (back != nullptr && back->summary.has_value()) {
            MIRAGE_CHECK(*back->summary == "step budget exhausted");
        }
    }
    for (
        const char *payload : std::vector<const char *>{
            R"({"v":1,"seq":1,"event":"workflow.run_updated","run_id":"r","state":"running","run_epoch":0})",
            R"({"v":1,"seq":1,"event":"workflow.run_updated","run_id":"r","workflow_id":"w","state":"zombie","run_epoch":0})",
            R"({"v":1,"seq":1,"event":"workflow.run_updated","run_id":"r","workflow_id":"w","state":"running","run_epoch":-1})"}) {
        const ipc::EventDecode decoded = ipc::decode_event(payload);
        MIRAGE_CHECK(!decoded.ok);
    }
}

void scenario_step_kind_names() {
    MIRAGE_CHECK(std::string(ipc::step_kind_name(ipc::StepKind::FilesystemRead)) ==
                 "filesystem.read");
    MIRAGE_CHECK(std::string(ipc::step_kind_name(ipc::StepKind::ProcessExecute)) ==
                 "process.execute");

    // The name parser (M1-07 recovery hydration) is the exact inverse.
    const auto read_kind = ipc::step_kind_from_name("filesystem.read");
    MIRAGE_CHECK(read_kind.has_value() && *read_kind == ipc::StepKind::FilesystemRead);
    const auto execute_kind = ipc::step_kind_from_name("process.execute");
    MIRAGE_CHECK(execute_kind.has_value() && *execute_kind == ipc::StepKind::ProcessExecute);
    MIRAGE_CHECK(!ipc::step_kind_from_name("").has_value());
    MIRAGE_CHECK(!ipc::step_kind_from_name("filesystem.read ").has_value());
    MIRAGE_CHECK(!ipc::step_kind_from_name("filesystem.write").has_value());
    MIRAGE_CHECK(!ipc::step_kind_from_name("process.exec").has_value());
}

void scenario_step_permission_wire_compatibility() {
    // The encoder always writes the permission member, even for a step the
    // gate has not judged (DEC-010 wire shape).
    {
        ipc::Response response;
        response.ok = true;
        response.id = 91;
        ipc::InspectTask inspect;
        inspect.id = "task-perm";
        inspect.goal = "wire shape probe";
        inspect.progress = "Active";
        ipc::StepView pending;
        pending.index = 0;
        pending.kind = "filesystem.read";
        pending.status = "pending";
        inspect.steps.push_back(std::move(pending));
        response.payload = std::move(inspect);

        const std::string wire = ipc::encode_response(response);
        MIRAGE_CHECK(wire.find("\"permission\"") != std::string::npos);

        const ipc::ResponseDecode decoded = ipc::decode_response(wire);
        MIRAGE_CHECK(decoded.ok);
        const auto *view = std::get_if<ipc::InspectTask>(&decoded.response.payload);
        MIRAGE_CHECK(view != nullptr);
        if (view != nullptr && !view->steps.empty()) {
            MIRAGE_CHECK(view->steps[0].permission.empty());
        }
    }
    // Backward compatibility in the other direction: an inspect produced by
    // a pre-M1-06 peer carries no permission member at all; the decoder
    // accepts it and reports the outcome as empty.
    {
        const ipc::ResponseDecode decoded = ipc::decode_response(
            R"({"v":1,"id":92,"ok":true,"task":{"id":"task-old","goal":"legacy",)"
            R"("progress":"Completed","success":true,"steps":[{)"
            R"("index":0,"kind":"process.execute","status":"ok",)"
            R"("operation_id":"aa11bb11aa11bb11aa11bb11aa11bb11","ok":true,)"
            R"("exit_code":0,"result":"out","result_truncated":false,"error":""}]}})");
        MIRAGE_CHECK(decoded.ok);
        const auto *view = std::get_if<ipc::InspectTask>(&decoded.response.payload);
        MIRAGE_CHECK(view != nullptr);
        if (view != nullptr) {
            MIRAGE_CHECK(view->progress == "Completed");
            MIRAGE_CHECK(view->steps.size() == 1);
            if (view->steps.size() == 1) {
                MIRAGE_CHECK(view->steps[0].status == "ok");
                MIRAGE_CHECK(view->steps[0].permission.empty());
                MIRAGE_CHECK(view->steps[0].result == "out");
            }
        }
    }
}

// --- endpoint helpers -------------------------------------------------------

void scenario_socket_directory_components() {
    MIRAGE_CHECK(ipc::socket_directory("/run/mirage/mirage-service.sock") == "/run/mirage");
    MIRAGE_CHECK(ipc::socket_directory("/mirage-service.sock") == "/");
    MIRAGE_CHECK(ipc::socket_directory("plain-name.sock") == ".");
}

void scenario_default_socket_path_follows_xdg() {
    const char *previous = std::getenv("XDG_RUNTIME_DIR");
    const std::string saved = previous != nullptr ? previous : "";

    ::setenv("XDG_RUNTIME_DIR", "/tmp/xdg-probe-mirage", 1);
    MIRAGE_CHECK(ipc::default_socket_path() == "/tmp/xdg-probe-mirage/mirage/mirage-service.sock");

    // An empty value must fall back like an unset one.
    ::setenv("XDG_RUNTIME_DIR", "", 1);
    MIRAGE_CHECK(ipc::default_socket_path() ==
                 "/tmp/mirage-" + std::to_string(::getuid()) + "/mirage-service.sock");

    ::unsetenv("XDG_RUNTIME_DIR");
    MIRAGE_CHECK(ipc::default_socket_path() ==
                 "/tmp/mirage-" + std::to_string(::getuid()) + "/mirage-service.sock");

    if (previous != nullptr) {
        ::setenv("XDG_RUNTIME_DIR", saved.c_str(), 1);
    } else {
        ::unsetenv("XDG_RUNTIME_DIR");
    }
}

// --- transport --------------------------------------------------------------

ipc::IpcStream accept_pending(ipc::IpcListener &listener) {
    const auto deadline = std::chrono::steady_clock::now() + kBudget;
    for (;;) {
        std::string diagnostic;
        ipc::IpcStream peer = listener.accept(diagnostic);
        if (peer.valid()) {
            return peer;
        }
        if (std::chrono::steady_clock::now() >= deadline ||
            !mirage::testing::poll_fd(listener.handle(), POLLIN, std::chrono::milliseconds{50})) {
            return peer;
        }
    }
}

void scenario_transport_echo_round_trip() {
    TempDir dir;
    const std::string path = (dir.root() / "echo.sock").string();
    std::string diagnostic;
    ipc::IpcListener listener = ipc::IpcListener::bind(path, diagnostic);
    MIRAGE_CHECK(listener.valid());
    MIRAGE_CHECK(std::filesystem::exists(path));

    std::string connect_diagnostic;
    ipc::IpcStream client_side = ipc::connect_stream(path, kBudget, connect_diagnostic);
    MIRAGE_CHECK(client_side.valid());
    ipc::IpcStream server_side = accept_pending(listener);
    MIRAGE_CHECK(server_side.valid());

    std::string client_buffer;
    std::string server_buffer;
    MIRAGE_CHECK(mirage::testing::write_all(client_side, ipc::make_frame("ping-payload"), kBudget));
    const FrameRead request = mirage::testing::read_frame(server_side, server_buffer, kBudget);
    MIRAGE_CHECK(request.status == FrameRead::Status::Message);
    MIRAGE_CHECK(request.message == "ping-payload");

    MIRAGE_CHECK(mirage::testing::write_all(server_side, ipc::make_frame("pong-payload"), kBudget));
    const FrameRead reply = mirage::testing::read_frame(client_side, client_buffer, kBudget);
    MIRAGE_CHECK(reply.status == FrameRead::Status::Message);
    MIRAGE_CHECK(reply.message == "pong-payload");
}

/// Drives one oversized frame across the socket by pumping both endpoints
/// from the calling thread. A frame larger than the kernel socket buffer
/// cannot cross in one sequential push (the writer would stall in poll while
/// nobody drains the peer), so writer and reader alternate small steps — the
/// same interleaving the real service loop performs from its side.
bool pump_frame(ipc::IpcStream &writer, ipc::IpcStream &reader, const std::string &frame,
                std::string &reader_buffer, std::string &received) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
    std::size_t sent = 0;
    received.clear();
    for (;;) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        if (sent < frame.size() &&
            mirage::testing::poll_fd(writer.handle(), POLLOUT, std::chrono::milliseconds{20})) {
            const ipc::IoResult result =
                writer.write_some(frame.data() + sent, frame.size() - sent);
            if (result.status == ipc::IoStatus::Ok) {
                sent += result.bytes;
            } else if (result.status == ipc::IoStatus::Closed ||
                       result.status == ipc::IoStatus::Error) {
                return false;
            }
        }
        if (mirage::testing::poll_fd(reader.handle(), POLLIN, std::chrono::milliseconds{20})) {
            char chunk[8192];
            const ipc::IoResult result = reader.read_some(chunk, sizeof(chunk));
            if (result.status == ipc::IoStatus::Ok) {
                reader_buffer.append(chunk, result.bytes);
            } else if (result.status != ipc::IoStatus::WouldBlock) {
                return false;
            }
        }
        const ipc::FrameExtraction extraction = ipc::try_extract_frame(reader_buffer);
        if (extraction.status == ipc::FrameExtract::Message) {
            received = extraction.message;
            return true;
        }
        if (extraction.status == ipc::FrameExtract::ProtocolError) {
            return false;
        }
    }
}

void scenario_transport_large_message_fragmentation() {
    TempDir dir;
    const std::string path = (dir.root() / "bulk.sock").string();
    std::string diagnostic;
    ipc::IpcListener listener = ipc::IpcListener::bind(path, diagnostic);
    MIRAGE_CHECK(listener.valid());

    std::string connect_diagnostic;
    ipc::IpcStream client_side = ipc::connect_stream(path, kBudget, connect_diagnostic);
    MIRAGE_CHECK(client_side.valid());
    ipc::IpcStream server_side = accept_pending(listener);
    MIRAGE_CHECK(server_side.valid());

    // 300 KiB: far beyond one socket buffer, so both directions must chunk
    // through WouldBlock/retry instead of a single syscall.
    std::string payload;
    for (int block = 0; block < 30000; ++block) {
        payload += "0123456789";
    }
    MIRAGE_CHECK(payload.size() == 300000);
    MIRAGE_CHECK(payload.size() < ipc::kMaxFrameBytes);

    std::string client_buffer;
    std::string server_buffer;
    std::string received;
    MIRAGE_CHECK(
        pump_frame(client_side, server_side, ipc::make_frame(payload), server_buffer, received));
    MIRAGE_CHECK(received == payload);

    MIRAGE_CHECK(
        pump_frame(server_side, client_side, ipc::make_frame(payload), client_buffer, received));
    MIRAGE_CHECK(received == payload);
}

void scenario_transport_accept_without_pending_connection() {
    TempDir dir;
    const std::string path = (dir.root() / "quiet.sock").string();
    std::string diagnostic;
    ipc::IpcListener listener = ipc::IpcListener::bind(path, diagnostic);
    MIRAGE_CHECK(listener.valid());

    std::string accept_diagnostic;
    const ipc::IpcStream peer = listener.accept(accept_diagnostic);
    MIRAGE_CHECK(!peer.valid()); // WouldBlock semantics: nothing pending
}

void scenario_transport_double_bind_rejected() {
    TempDir dir;
    const std::string path = (dir.root() / "busy.sock").string();
    std::string diagnostic;
    ipc::IpcListener first = ipc::IpcListener::bind(path, diagnostic);
    MIRAGE_CHECK(first.valid());
    MIRAGE_CHECK(ipc::endpoint_has_listener(path, std::chrono::milliseconds{500}));

    std::string second_diagnostic;
    ipc::IpcListener second = ipc::IpcListener::bind(path, second_diagnostic);
    MIRAGE_CHECK(!second.valid());
    MIRAGE_CHECK(second_diagnostic.find("already listening") != std::string::npos);

    // The live listener is untouched by the failed takeover attempt.
    MIRAGE_CHECK(first.valid());
    MIRAGE_CHECK(std::filesystem::exists(path));
}

void scenario_transport_listener_close_removes_socket() {
    TempDir dir;
    const std::string path = (dir.root() / "gone.sock").string();
    std::string diagnostic;
    ipc::IpcListener listener = ipc::IpcListener::bind(path, diagnostic);
    MIRAGE_CHECK(listener.valid());
    MIRAGE_CHECK(std::filesystem::exists(path));

    listener.close();
    MIRAGE_CHECK(!std::filesystem::exists(path));
    MIRAGE_CHECK(!ipc::endpoint_has_listener(path, std::chrono::milliseconds{500}));
}

void scenario_transport_stale_regular_file_takeover() {
    TempDir dir;
    const std::string path = (dir.root() / "leftover.sock").string();
    {
        std::FILE *file = std::fopen(path.c_str(), "w");
        MIRAGE_CHECK(file != nullptr);
        if (file != nullptr) {
            std::fputs("not a socket", file);
            std::fclose(file);
        }
    }
    MIRAGE_CHECK(!ipc::endpoint_has_listener(path, std::chrono::milliseconds{500}));

    std::string diagnostic;
    ipc::IpcListener listener = ipc::IpcListener::bind(path, diagnostic);
    MIRAGE_CHECK(listener.valid());
    MIRAGE_CHECK(std::filesystem::exists(path));
}

void scenario_transport_stale_orphan_socket_takeover() {
    TempDir dir;
    const std::string path = (dir.root() / "orphan.sock").string();

    // A socket file left behind by a crashed process: bound once, then the
    // fd was closed without unlinking. Nothing listens behind it.
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    MIRAGE_CHECK(fd >= 0);
    if (fd >= 0) {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        ::strncpy(address.sun_path, path.c_str(), sizeof(address.sun_path) - 1);
        MIRAGE_CHECK(::bind(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) ==
                     0);
        ::close(fd);
    }
    MIRAGE_CHECK(std::filesystem::exists(path));
    MIRAGE_CHECK(!ipc::endpoint_has_listener(path, std::chrono::milliseconds{500}));

    std::string diagnostic;
    ipc::IpcListener listener = ipc::IpcListener::bind(path, diagnostic);
    MIRAGE_CHECK(listener.valid());

    // A client can reach the new listener through the recreated file.
    std::string connect_diagnostic;
    ipc::IpcStream stream = ipc::connect_stream(path, kBudget, connect_diagnostic);
    MIRAGE_CHECK(stream.valid());
}

void scenario_transport_connect_missing_path_fails() {
    TempDir dir;
    const std::string path = (dir.root() / "never.sock").string();

    MIRAGE_CHECK(!ipc::endpoint_has_listener(path, std::chrono::milliseconds{500}));
    std::string diagnostic;
    const ipc::IpcStream stream = ipc::connect_stream(path, kBudget, diagnostic);
    MIRAGE_CHECK(!stream.valid());
    MIRAGE_CHECK(!diagnostic.empty());
}

void scenario_transport_creates_missing_socket_directory() {
    TempDir dir;
    const std::string path = (dir.root() / "created" / "late.sock").string();
    std::string diagnostic;
    ipc::IpcListener listener = ipc::IpcListener::bind(path, diagnostic);
    MIRAGE_CHECK(listener.valid());
    MIRAGE_CHECK(std::filesystem::exists(path));

    std::error_code error;
    const auto permissions = std::filesystem::status(dir.root() / "created", error);
    MIRAGE_CHECK(!error);
    MIRAGE_CHECK((permissions.permissions() & std::filesystem::perms::group_all) ==
                 std::filesystem::perms::none);
    MIRAGE_CHECK((permissions.permissions() & std::filesystem::perms::others_all) ==
                 std::filesystem::perms::none);
}

// --- IpcClient --------------------------------------------------------------

void scenario_client_unavailable_on_missing_endpoint() {
    TempDir dir;
    const std::string path = (dir.root() / "absent.sock").string();
    ipc::IpcClient client(path);

    const ipc::Response response = client.call(ipc::HelloRequest{}, std::chrono::seconds{2});
    MIRAGE_CHECK(!response.ok);
    MIRAGE_CHECK(response.error.code == "unavailable");
    MIRAGE_CHECK(!response.error.message.empty());
}

void scenario_client_call_against_live_listener() {
    TempDir dir;
    const std::string path = (dir.root() / "echo-service.sock").string();
    std::string diagnostic;
    ipc::IpcListener listener = ipc::IpcListener::bind(path, diagnostic);
    MIRAGE_CHECK(listener.valid());

    // Minimal echo responder as a forked process: the only concurrency the
    // harness needs, and the same fork shape the CLI itself uses to launch
    // mirage-service (DEC-007 item 6). The child shares the listening fd,
    // answers one hello frame and exits immediately.
    const pid_t child = ::fork();
    MIRAGE_CHECK(child >= 0);
    if (child == 0) {
        ::pollfd listen_descriptor{};
        listen_descriptor.fd = listener.handle();
        listen_descriptor.events = POLLIN;
        if (::poll(&listen_descriptor, 1, 3000) == 1) {
            std::string accept_diagnostic;
            ipc::IpcStream peer = listener.accept(accept_diagnostic);
            if (peer.valid()) {
                ::pollfd peer_descriptor{};
                peer_descriptor.fd = peer.handle();
                peer_descriptor.events = POLLIN;
                if (::poll(&peer_descriptor, 1, 3000) == 1) {
                    char scratch[512];
                    (void)peer.read_some(scratch, sizeof(scratch));
                    // IpcClient always correlates with id 1.
                    const std::string response =
                        ipc::make_frame(R"({"v":1,"id":1,"ok":true,"service":"ipc-echo",)"
                                        R"("mirage_version":"test","mira_core_version":"0.0.0",)"
                                        R"("host_status":"Running","protocol":1})");
                    std::size_t sent = 0;
                    while (sent < response.size()) {
                        const ipc::IoResult result =
                            peer.write_some(response.data() + sent, response.size() - sent);
                        if (result.status == ipc::IoStatus::Ok) {
                            sent += result.bytes;
                            continue;
                        }
                        if (result.status == ipc::IoStatus::WouldBlock) {
                            continue;
                        }
                        break;
                    }
                }
            }
        }
        ::_exit(0);
    }
    if (child < 0) {
        return;
    }

    ipc::IpcClient client(path);
    const ipc::Response response = client.call(ipc::HelloRequest{}, std::chrono::seconds{5});
    MIRAGE_CHECK(response.ok);
    MIRAGE_CHECK(response.id == 1);
    const auto *identity = std::get_if<ipc::ServiceIdentity>(&response.payload);
    MIRAGE_CHECK(identity != nullptr);
    if (identity != nullptr) {
        MIRAGE_CHECK(identity->name == "ipc-echo");
        MIRAGE_CHECK(identity->protocol == 1);
    }

    int child_status = 0;
    MIRAGE_CHECK(::waitpid(child, &child_status, 0) == child);
    MIRAGE_CHECK(WIFEXITED(child_status));
    MIRAGE_CHECK(WEXITSTATUS(child_status) == 0);
}

void run_scenario(const char *name, void (*scenario)()) {
    std::fprintf(stderr, "[ipc_protocol_test] scenario: %s\n", name);
    scenario();
}

} // namespace

void scenario_chat_preview() {
    auto opt_in = ipc::decode_request(ipc::encode_request(1, ipc::SubscribeEventsRequest{true}));
    MIRAGE_CHECK(opt_in.ok && std::get<ipc::SubscribeEventsRequest>(opt_in.body).chat_preview);
    auto old = ipc::decode_request(ipc::encode_request(1, ipc::SubscribeEventsRequest{}));
    MIRAGE_CHECK(old.ok && !std::get<ipc::SubscribeEventsRequest>(old.body).chat_preview);
    MIRAGE_CHECK(!ipc::decode_request(R"({"id":1,"op":"events.subscribe","chat_preview":1})").ok);
    ipc::ChatPreviewEvent preview{"session", "turn", "request", "中文增量", 2, false};
    auto decoded = ipc::decode_event(ipc::encode_event({7, preview}));
    MIRAGE_CHECK(decoded.ok);
    MIRAGE_CHECK(std::get<ipc::ChatPreviewEvent>(decoded.event.payload).text == "中文增量");
    preview.text = "";
    MIRAGE_CHECK(ipc::decode_event(ipc::encode_event({8, preview})).ok);
    preview.text = std::string(16385, 'x');
    MIRAGE_CHECK(!ipc::decode_event(ipc::encode_event({8, preview})).ok);
    preview.text = "x";
    preview.sequence = 0;
    MIRAGE_CHECK(!ipc::decode_event(ipc::encode_event({8, preview})).ok);
    preview.sequence = 1;
    preview.request_id = "";
    MIRAGE_CHECK(!ipc::decode_event(ipc::encode_event({8, preview})).ok);
}

void scenario_vision_configuration() {
    MIRAGE_CHECK(ipc::decode_request(ipc::encode_request(1, ipc::GetVisionRequest{})).ok);
    const auto request = ipc::decode_request(
        ipc::encode_request(2, ipc::SetVisionRequest{"/tmp/visual resources/a.json"}));
    MIRAGE_CHECK(request.ok && std::get<ipc::SetVisionRequest>(request.body).ocr_manifest ==
                                   "/tmp/visual resources/a.json");
    MIRAGE_CHECK(request.ok && !std::get<ipc::SetVisionRequest>(request.body).temporal_motion);
    for (const bool enabled : {false, true}) {
        const auto toggle =
            ipc::decode_request(ipc::encode_request(4, ipc::SetVisionRequest{"", enabled}));
        MIRAGE_CHECK(toggle.ok &&
                     std::get<ipc::SetVisionRequest>(toggle.body).temporal_motion == enabled);
        const auto preference = ipc::decode_request(
            ipc::encode_request(5, ipc::SetVisionRequest{std::nullopt, enabled}));
        MIRAGE_CHECK(preference.ok &&
                     !std::get<ipc::SetVisionRequest>(preference.body).ocr_manifest &&
                     std::get<ipc::SetVisionRequest>(preference.body).temporal_motion == enabled);
    }
    for (const auto *bad :
         {R"({"id":1,"op":"vision.set"})", R"({"id":1,"op":"vision.set","ocr_manifest":1})",
          R"({"id":1,"op":"vision.set","ocr_manifest":null,"temporal_motion":false})",
          R"({"id":1,"op":"vision.set","temporal_motion":null})",
          R"({"id":1,"op":"vision.set","ocr_manifest":"/a\u0000b"})",
          R"({"id":1,"op":"vision.set","ocr_manifest":"","temporal_motion":null})",
          R"({"id":1,"op":"vision.set","ocr_manifest":"","temporal_motion":"true"})"})
        MIRAGE_CHECK(!ipc::decode_request(bad).ok);
    MIRAGE_CHECK(
        !ipc::decode_request(ipc::encode_request(3, ipc::SetVisionRequest{std::string(4097, 'a')}))
             .ok);
    ipc::Response response;
    response.id = 1;
    response.ok = true;
    response.payload = ipc::VisionConfiguration{"/tmp/new.json", "/tmp/old.json", true, true, true};
    const auto encoded = ipc::encode_response(response);
    const auto decoded = ipc::decode_response(encoded);
    MIRAGE_CHECK(decoded.ok);
    MIRAGE_CHECK(decoded.ok && ipc::encode_response(decoded.response) == encoded);
    MIRAGE_CHECK(decoded.ok &&
                 !std::get<ipc::VisionConfiguration>(decoded.response.payload).temporal_motion);
    response.payload = ipc::VisionConfiguration{"", "", true, false, true, true, false, true};
    const auto configured = ipc::decode_response(ipc::encode_response(response));
    MIRAGE_CHECK(configured.ok &&
                 std::get<ipc::VisionConfiguration>(configured.response.payload).temporal_motion ==
                     true);
    MIRAGE_CHECK(
        !ipc::decode_response(
             R"({"id":1,"ok":true,"vision_manifest":"","active_manifest":"","vision_supported":true,"vision_running":false,"restart_required":false,"temporal_motion":true})")
             .ok);
    response.payload = ipc::VisionConfiguration{"", "", false, false, false};
    MIRAGE_CHECK(ipc::decode_response(ipc::encode_response(response)).ok);
    response.payload = ipc::VisionConfiguration{std::string(4097, 'a'), "", false, false, false};
    MIRAGE_CHECK(!ipc::decode_response(ipc::encode_response(response)).ok);
}

void scenario_session_context_usage() {
    ipc::Response response;
    response.id = 1;
    response.ok = true;
    ipc::DialogHistory history;
    history.session_id = "session";
    auto round_trip = [&] {
        response.payload = history;
        return ipc::decode_response(ipc::encode_response(response));
    };
    auto legacy = round_trip();
    MIRAGE_CHECK(legacy.ok &&
                 !std::get<ipc::DialogHistory>(legacy.response.payload).context_usage_sequence);
    history.context_usage_sequence = 7;
    history.context_usage = ipc::ContextUsage{8192, 32768, "fixture"};
    const auto restored = round_trip();
    MIRAGE_CHECK(restored.ok);
    if (restored.ok) {
        const auto &snapshot = std::get<ipc::DialogHistory>(restored.response.payload);
        MIRAGE_CHECK(snapshot.turns.empty() && snapshot.context_usage_sequence == 7 &&
                     snapshot.context_usage && snapshot.context_usage->input_tokens == 8192 &&
                     snapshot.context_usage->window_tokens == 32768 &&
                     snapshot.context_usage->model == "fixture" &&
                     !snapshot.context_usage->estimated);
    }
    history.context_usage->estimated = true;
    const auto estimated = round_trip();
    MIRAGE_CHECK(estimated.ok &&
                 std::get<ipc::DialogHistory>(estimated.response.payload).context_usage->estimated);
    response.payload = history;
    auto invalid_estimate = ipc::encode_response(response);
    const auto estimate_at = invalid_estimate.find("\"estimated\":true");
    MIRAGE_CHECK(estimate_at != std::string::npos);
    if (estimate_at != std::string::npos) {
        invalid_estimate.replace(estimate_at, 16, "\"estimated\":\"true\"");
        MIRAGE_CHECK(!ipc::decode_response(invalid_estimate).ok);
    }
    history.context_usage_sequence.reset();
    MIRAGE_CHECK(!round_trip().ok);
    history.context_usage_sequence = 0;
    MIRAGE_CHECK(!round_trip().ok);
    history.context_usage.reset();
    MIRAGE_CHECK(round_trip().ok);
    history.context_usage_sequence = 8;
    const auto unknown = round_trip();
    MIRAGE_CHECK(
        unknown.ok && !std::get<ipc::DialogHistory>(unknown.response.payload).context_usage &&
        std::get<ipc::DialogHistory>(unknown.response.payload).context_usage_sequence == 8);
    history.context_usage_sequence = static_cast<std::uint64_t>(-1);
    MIRAGE_CHECK(!round_trip().ok);
    history.context_usage_sequence = 9;
    history.context_usage = ipc::ContextUsage{2000000001, 32768, "fixture"};
    MIRAGE_CHECK(!round_trip().ok);
}

// MIRA-20261022-001 / DEC-112: the structured dialog-turn failure category.
// "output_limit" rides failed settlements only, from the closed vocabulary,
// and is absent on unclassified failures; every violation is a decode error.
void scenario_dialog_turn_error_kind() {
    constexpr const char *kTruncationError =
        "the reply was cut off by the model output token limit";
    // session.chat_updated: the classified failed settlement round-trips.
    {
        ipc::ChatTurnUpdatedEvent event;
        event.session_id = "session-1";
        event.turn_id = "turn-1";
        event.status = "failed";
        event.user_text = "写一首长诗";
        event.error = kTruncationError;
        event.has_error = true;
        event.error_kind = "output_limit";
        event.has_error_kind = true;
        event.sequence = 4;
        const std::string payload = ipc::encode_event(ipc::Event{9, event});
        MIRAGE_CHECK(payload.find("\"error_kind\":\"output_limit\"") != std::string::npos);
        const ipc::EventDecode decoded = ipc::decode_event(payload);
        MIRAGE_CHECK(decoded.ok);
        const auto *back = std::get_if<ipc::ChatTurnUpdatedEvent>(&decoded.event.payload);
        MIRAGE_CHECK(back != nullptr);
        if (back != nullptr) {
            MIRAGE_CHECK(back->status == "failed");
            MIRAGE_CHECK(back->has_error && back->error == kTruncationError);
            MIRAGE_CHECK(back->has_error_kind && back->error_kind == "output_limit");
        }
    }
    // An unclassified failed settlement carries no error_kind and decodes with
    // the category absent.
    {
        ipc::ChatTurnUpdatedEvent event;
        event.session_id = "session-1";
        event.turn_id = "turn-2";
        event.status = "failed";
        event.user_text = "plain failure";
        event.error = "model layer did not complete the turn (status 5)";
        event.has_error = true;
        event.sequence = 5;
        const ipc::EventDecode decoded =
            ipc::decode_event(ipc::encode_event(ipc::Event{10, event}));
        MIRAGE_CHECK(decoded.ok);
        const auto *back = std::get_if<ipc::ChatTurnUpdatedEvent>(&decoded.event.payload);
        MIRAGE_CHECK(back != nullptr);
        if (back != nullptr) {
            MIRAGE_CHECK(!back->has_error_kind && back->error_kind.empty());
        }
    }
    // The category is present exactly when status is "failed": a non-failed
    // event carrying it is rejected.
    {
        ipc::ChatTurnUpdatedEvent event;
        event.session_id = "session-1";
        event.turn_id = "turn-3";
        event.status = "ok";
        event.user_text = "ok but miscategorized";
        event.reply_text = "done";
        event.has_reply = true;
        event.error_kind = "output_limit";
        event.has_error_kind = true; // encoder writes it; decode must refuse
        event.sequence = 6;
        const ipc::EventDecode decoded =
            ipc::decode_event(ipc::encode_event(ipc::Event{11, event}));
        MIRAGE_CHECK(!decoded.ok);
        MIRAGE_CHECK(decoded.error.find("error_kind") != std::string::npos);
    }
    // Wire-level rejections over the same envelope: unknown category,
    // non-string category.
    for (const char *payload : std::vector<const char *>{
             R"({"v":1,"seq":1,"event":"session.chat_updated","session_id":"s","turn_id":"t",)"
             R"("status":"failed","user_text":"u","sequence":1,"error":"boom",)"
             R"("error_kind":"mystery"})",
             R"({"v":1,"seq":1,"event":"session.chat_updated","session_id":"s","turn_id":"t",)"
             R"("status":"failed","user_text":"u","sequence":1,"error":"boom",)"
             R"("error_kind":7})"}) {
        const ipc::EventDecode decoded = ipc::decode_event(payload);
        MIRAGE_CHECK(!decoded.ok);
        MIRAGE_CHECK(!decoded.error.empty());
    }

    // session.chat.history: the classified failed turn round-trips through
    // the DialogHistory response payload.
    {
        ipc::DialogHistory history;
        history.session_id = "session-1";
        ipc::DialogTurnEntry failed;
        failed.turn_id = "turn-1";
        failed.status = "failed";
        failed.user_text = "写一首长诗";
        failed.error = kTruncationError;
        failed.has_error = true;
        failed.error_kind = "output_limit";
        failed.has_error_kind = true;
        failed.sequence = 1;
        failed.recorded_at_ms = 1760000000000;
        history.turns.push_back(failed);
        ipc::DialogTurnEntry unclassified;
        unclassified.turn_id = "turn-2";
        unclassified.status = "failed";
        unclassified.user_text = "plain failure";
        unclassified.error = "model layer did not complete the turn (status 5)";
        unclassified.has_error = true;
        unclassified.sequence = 2;
        unclassified.recorded_at_ms = 1760000001000;
        history.turns.push_back(unclassified);
        ipc::Response response;
        response.ok = true;
        response.id = 21;
        response.payload = history;
        const std::string wire = ipc::encode_response(response);
        MIRAGE_CHECK(wire.find("\"error_kind\":\"output_limit\"") != std::string::npos);
        // The unclassified turn writes no error_kind member at all.
        MIRAGE_CHECK(wire.find("plain failure") != std::string::npos);
        const ipc::ResponseDecode decoded = ipc::decode_response(wire);
        MIRAGE_CHECK(decoded.ok);
        const auto *back = std::get_if<ipc::DialogHistory>(&decoded.response.payload);
        MIRAGE_CHECK(back != nullptr);
        if (back != nullptr && back->turns.size() == 2) {
            MIRAGE_CHECK(back->turns[0].has_error_kind &&
                         back->turns[0].error_kind == "output_limit");
            MIRAGE_CHECK(back->turns[0].has_error && back->turns[0].error == kTruncationError);
            MIRAGE_CHECK(!back->turns[1].has_error_kind && back->turns[1].error_kind.empty());
        } else {
            MIRAGE_CHECK(false);
        }
    }
    // Wire-level rejections on the history face: unknown category, non-string
    // category, and a category on a non-failed turn.
    const std::string classified_turn =
        R"({"turn_id":"t","status":"failed","user_text":"u","sequence":1,)"
        R"("recorded_at_ms":1,"error":"boom","error_kind":)";
    const std::string miscategorized_turn =
        R"({"turn_id":"t","status":"ok","user_text":"u","sequence":1,)"
        R"("recorded_at_ms":1,"reply_text":"r","error_kind":)";
    for (const std::string &turn : {classified_turn + R"("mystery"})", classified_turn + "7}",
                                    miscategorized_turn + R"("output_limit"})"}) {
        const std::string wire =
            R"({"v":1,"id":22,"ok":true,"session_id":"s","truncated":false,"turns":[)" + turn +
            R"(]})";
        const ipc::ResponseDecode decoded = ipc::decode_response(wire);
        MIRAGE_CHECK(!decoded.ok);
        MIRAGE_CHECK(!decoded.error.empty());
    }
}

int main() {
    scenario_session_context_usage();
    scenario_dialog_turn_error_kind();
    scenario_vision_configuration();
    run_scenario("chat_preview", scenario_chat_preview);
    run_scenario("framing_round_trip", scenario_framing_round_trip);
    run_scenario("workflow_recovery", scenario_workflow_recovery);
    run_scenario("user_memory_erasure", scenario_user_memory_erasure);
    run_scenario("workflow_learning_status", scenario_workflow_learning_status);
    run_scenario("agent_experience_lookup", scenario_agent_experience_lookup);
    run_scenario("framing_little_endian_header", scenario_framing_little_endian_header);
    run_scenario("framing_empty_payload", scenario_framing_empty_payload);
    run_scenario("framing_partial_feeds", scenario_framing_partial_feeds);
    run_scenario("framing_two_frames_back_to_back", scenario_framing_two_frames_back_to_back);
    run_scenario("framing_oversized_length_rejected", scenario_framing_oversized_length_rejected);
    run_scenario("framing_cap_length_accepted", scenario_framing_cap_length_accepted);
    run_scenario("request_round_trips", scenario_request_round_trips);
    run_scenario("request_rejects_malformed_payloads", scenario_request_rejects_malformed_payloads);
    run_scenario("workflow_requests_round_trip", scenario_workflow_requests_round_trip);
    run_scenario("workflow_experience_budgets", scenario_workflow_experience_budgets);
    run_scenario("workflow_requests_reject_malformed_payloads",
                 scenario_workflow_requests_reject_malformed_payloads);
    run_scenario("workflow_responses_round_trip", scenario_workflow_responses_round_trip);
    run_scenario("workflow_responses_reject_malformed_payloads",
                 scenario_workflow_responses_reject_malformed_payloads);
    run_scenario("workflow_run_updated_event_round_trip",
                 scenario_workflow_run_updated_event_round_trip);
    run_scenario("response_round_trips", scenario_response_round_trips);
    run_scenario("response_rejects_malformed_payloads",
                 scenario_response_rejects_malformed_payloads);
    run_scenario("step_kind_names", scenario_step_kind_names);
    run_scenario("step_permission_wire_compatibility", scenario_step_permission_wire_compatibility);
    run_scenario("socket_directory_components", scenario_socket_directory_components);
    run_scenario("default_socket_path_follows_xdg", scenario_default_socket_path_follows_xdg);
    run_scenario("transport_echo_round_trip", scenario_transport_echo_round_trip);
    run_scenario("transport_large_message_fragmentation",
                 scenario_transport_large_message_fragmentation);
    run_scenario("transport_accept_without_pending_connection",
                 scenario_transport_accept_without_pending_connection);
    run_scenario("transport_double_bind_rejected", scenario_transport_double_bind_rejected);
    run_scenario("transport_listener_close_removes_socket",
                 scenario_transport_listener_close_removes_socket);
    run_scenario("transport_stale_regular_file_takeover",
                 scenario_transport_stale_regular_file_takeover);
    run_scenario("transport_stale_orphan_socket_takeover",
                 scenario_transport_stale_orphan_socket_takeover);
    run_scenario("transport_connect_missing_path_fails",
                 scenario_transport_connect_missing_path_fails);
    run_scenario("transport_creates_missing_socket_directory",
                 scenario_transport_creates_missing_socket_directory);
    run_scenario("client_unavailable_on_missing_endpoint",
                 scenario_client_unavailable_on_missing_endpoint);
    run_scenario("client_call_against_live_listener", scenario_client_call_against_live_listener);
    return mirage::testing::finish("ipc_protocol_test");
}
