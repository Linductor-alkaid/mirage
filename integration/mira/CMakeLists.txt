# Contract-facing adapter between Mirage and the hosted Mira instance.
# The concrete binding lives here because it is the one layer allowed to
# include the pinned Mira headers (DEC-003); its public surface translates
# between the pinned environment contract and mirage::desktop (DEC-008).
add_library(mirage_integration_mira STATIC
    src/agent_task_experience.cpp
    src/dialog_history.cpp
    src/basic_agent_toolset.cpp
    src/desktop_atom_toolset.cpp
    src/ime_text_input.cpp
    src/ime_pinyin_planner.cpp
    src/desktop_ime_input.cpp
    src/controlled_input_session.cpp
    src/controlled_input_tools.cpp
    src/desktop_action_verification.cpp
    src/desktop_context_builder.cpp
    src/desktop_ocr_tool.cpp
    src/desktop_image_supply.cpp
    src/desktop_perception.cpp
    src/perception_storyboard.cpp
    src/desktop_storyboard.cpp
    src/desktop_content_task.cpp
    src/desktop_shared_input.cpp
    src/desktop_visual_tools.cpp
    src/desktop_region_tools.cpp
    src/desktop_visual_knowledge.cpp
    src/desktop_png.cpp
    src/visual_memory.cpp
    src/visual_memory_write.cpp
    src/mira_environment_binding.cpp
    src/model_layer.cpp
    src/mcp_deployment.cpp
    src/model_catalog.cpp
    src/tool_alias_provider.cpp
    src/session_journal.cpp
    src/workflow_event_bridge.cpp
    src/workflow_learning_store.cpp
    # The model layer's credential resolver reads the environment per
    # platform (MSVC raises the CRT getenv as a warnings-as-errors
    # deprecation; DEC-017 / M4-06 toolchain fact).
    $<$<PLATFORM_ID:Windows>:src/model_layer_env_windows.cpp>
    $<$<NOT:$<PLATFORM_ID:Windows>>:src/model_layer_env_posix.cpp>
)
add_library(Mirage::integration_mira ALIAS mirage_integration_mira)

target_include_directories(mirage_integration_mira
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_compile_features(mirage_integration_mira PUBLIC cxx_std_20)
mirage_enable_warnings(mirage_integration_mira)

# The pinned socket transport's public header includes the pinned kairo
# fabric directly (model_layer.cpp consumes it); the headers are consumed as
# system headers so the pinned library's own warning hygiene stays out of
# Mirage's -Werror build (same consumption form as mira_core / the service).
target_include_directories(mirage_integration_mira SYSTEM PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/mira/third_party/kairo/include"
)

# The concrete binding header implements the pinned environment contract, so
# pinned include dirs propagate to consumers of this target by design; the
# desktop environment types are part of the adapter's public surface too.
# Mira::workflow backs the event bridge (DEC-023) and propagates the pinned
# workflow contract headers the same way.
target_link_libraries(mirage_integration_mira
    PUBLIC
        Mirage::desktop
        Mira::core
        Mira::workflow
    PRIVATE
        Mira::state_store
        Mira::memory_host
        # DEC-027 model layer: the pinned portable socket HTTP/SSE transport
        # (POSIX + Winsock). https endpoints fail closed unless a TLS channel
        # adapter was built by the pinned dependency (OpenSSL adapter on UNIX
        # where its configure found OpenSSL); the layer never downgrades.
        mirador::image
        Mira::net_transport
)

if(TARGET Mira::openssl_transport)
    target_link_libraries(mirage_integration_mira PRIVATE Mira::openssl_transport)
    target_compile_definitions(mirage_integration_mira PRIVATE MIRAGE_HAVE_OPENSSL_TLS)
endif()

if(TARGET Mira::png_adapter)
    target_link_libraries(mirage_integration_mira PRIVATE Mira::png_adapter)
    target_compile_definitions(mirage_integration_mira PRIVATE MIRAGE_HAVE_MIRA_PNG)
endif()

target_link_libraries(mirage_integration_mira PUBLIC Mirage::conversation)

# DEC-150: pure standard-library facade for native Workflow IR editing.
add_library(mirage_workflow_document STATIC src/workflow_document.cpp)
add_library(Mirage::workflow_document ALIAS mirage_workflow_document)
target_include_directories(mirage_workflow_document PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(mirage_workflow_document PRIVATE Mira::workflow)
target_compile_features(mirage_workflow_document PUBLIC cxx_std_20)
mirage_enable_warnings(mirage_workflow_document)
