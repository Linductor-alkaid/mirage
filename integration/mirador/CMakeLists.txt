add_library(mirage_integration_mirador STATIC
    src/continuous_capture_host.cpp
    src/continuous_desktop_session.cpp
    src/continuous_recognition_host.cpp
    src/continuous_image_observation.cpp
    src/layered_visual_sampler.cpp
    src/fake_visual_backend.cpp
    src/mirador_service.cpp
    src/ppocr_pipeline.cpp
    src/resident_desktop_perception.cpp
    src/visual_backend_registry.cpp
    src/visual_frame.cpp
    src/visual_mark_renderer.cpp
    src/visual_observation_mapper.cpp
    src/visual_observation_pipeline.cpp
    src/visual_object_tracking.cpp
    src/visual_session_host.cpp
    src/visual_template_index.cpp
)
add_library(Mirage::integration_mirador ALIAS mirage_integration_mirador)

target_include_directories(mirage_integration_mirador
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_compile_features(mirage_integration_mirador PUBLIC cxx_std_20)
mirage_enable_warnings(mirage_integration_mirador)

# Pinned mirador session pipeline, provided by Mira::perception_mirador
# (DEC-001). Per the M3-02/M3-04 consumption face the integration links the
# highest modules it uses: mirador::fusion carries the PerceptionSession and
# PUBLICly pulls mirador::image (frame conversion kernels) and mirador::cache
# (frame / capability caches, visual index); M3-04 adds mirador::geometry for
# the line-detection SPI and the closed-region proposals. PRIVATE: pinned
# headers must not leak through Mirage's public interface.
# M3-05 wires the pipeline onto the binding-facing visual interface. The
# concrete VisualObservationPipeline implements the pinned-free
# EnvironmentVisualPipeline that lives with the mira binding, so the
# interface target propagates (the binding itself stays unaware of the
# mirador side: composition roots link both and pass the pipeline through
# the abstract pointer).
target_link_libraries(mirage_integration_mirador
    PUBLIC
        Mirage::desktop
        Mirage::integration_mira
    PRIVATE
        Mira::perception_mirador
        Mira::core
        mirador::geometry
        mirador::render
)

# The M3-02 session adapter drives the pinned Executor fabric directly (the
# per-source blocking worker, DEC-016 decision 4); headers are consumed as
# SYSTEM headers so the pinned library's own warning hygiene stays out of
# Mirage's -Werror build, and the library is linked by file path so its
# non-SYSTEM interface include dirs do not leak into this target (same
# consumption form as the runtime service).
target_include_directories(mirage_integration_mirador SYSTEM PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/mira/third_party/kairo/include"
)
target_link_libraries(mirage_integration_mirador PRIVATE
    $<TARGET_FILE:kairo::kairo>
)
if(MIRAGE_WITH_PPOCR)
    target_compile_definitions(mirage_integration_mirador PRIVATE MIRAGE_WITH_PPOCR=1)
    target_link_libraries(mirage_integration_mirador PRIVATE mirador_ocr_ppocr)
endif()

if(MIRAGE_WITH_YOLO)
    target_compile_definitions(mirage_integration_mirador PRIVATE MIRAGE_WITH_YOLO=1)
    target_link_libraries(mirage_integration_mirador PRIVATE mirador_detector_yolo)
endif()
