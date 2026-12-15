include_guard(GLOBAL)

# mimalloc 2.2.4 installs a .CRT$XLB callback before the static CRT has
# initialized its locks. Clang's MS ABI emits __dyn_tls_on_demand_init for
# an unannotated external TLS heap pointer. That executes unrelated C++ TLS
# constructors (including random_device) under the loader lock, before main.
# The heap pointer is already statically initialized; make that guarantee
# explicit at both its declaration and its definition. Do not disable TLS
# initialization for application code.
function(perlin_mimalloc_static_tls source_dir)
    set(header "${source_dir}/include/mimalloc/prim.h")
    set(source "${source_dir}/src/init.c")
    if(NOT EXISTS "${header}" OR NOT EXISTS "${source}")
        message(FATAL_ERROR "Perlin: unexpected mimalloc source layout")
    endif()
    file(READ "${header}" header_contents)
    file(READ "${source}" source_contents)
    set(declaration "extern mi_decl_hidden mi_decl_thread mi_heap_t* _mi_heap_default;")
    set(definition "mi_decl_thread mi_heap_t* _mi_heap_default = (mi_heap_t*)&_mi_heap_empty;")
    set(patched_declaration "#if defined(PERLIN_MIMALLOC_CONSTINIT_TLS) && defined(__cplusplus)\n#define MI_PERLIN_CONSTINIT_TLS constinit\n#else\n#define MI_PERLIN_CONSTINIT_TLS\n#endif\nextern mi_decl_hidden mi_decl_thread MI_PERLIN_CONSTINIT_TLS mi_heap_t* _mi_heap_default;")
    set(patched_definition "mi_decl_thread MI_PERLIN_CONSTINIT_TLS mi_heap_t* _mi_heap_default = (mi_heap_t*)&_mi_heap_empty;")

    # Fail explicitly if a future version changes either declaration. A silent
    # failure would allow the Windows loader crash back into a release build.
    string(FIND "${header_contents}" "extern mi_decl_hidden mi_decl_thread MI_PERLIN_CONSTINIT_TLS mi_heap_t* _mi_heap_default;" header_patched)
    string(FIND "${source_contents}" "${patched_definition}" source_patched)
    if(header_patched EQUAL -1)
        string(FIND "${header_contents}" "${declaration}" header_original)
        if(header_original EQUAL -1)
            message(FATAL_ERROR "Perlin: mimalloc TLS declaration changed; review the startup workaround")
        endif()
        string(REPLACE "${declaration}" "${patched_declaration}" header_contents "${header_contents}")
    endif()
    if(source_patched EQUAL -1)
        string(FIND "${source_contents}" "${definition}" source_original)
        if(source_original EQUAL -1)
            message(FATAL_ERROR "Perlin: mimalloc TLS definition changed; review the startup workaround")
        endif()
        string(REPLACE "${definition}" "${patched_definition}" source_contents "${source_contents}")
    endif()
    if(header_patched EQUAL -1)
        file(WRITE "${header}" "${header_contents}")
    endif()
    if(source_patched EQUAL -1)
        file(WRITE "${source}" "${source_contents}")
    endif()
endfunction()

function(perlin_configure_mimalloc target source_dir)
    if(NOT WIN32 OR NOT MSVC)
        return()
    endif()
    perlin_mimalloc_static_tls("${source_dir}")
    # Upstream builds the allocator as C++17 under MSVC/clang-cl. Only this
    # target needs C++20 for constinit; its public C ABI is unchanged.
    set_target_properties(${target} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_compile_definitions(${target} PRIVATE PERLIN_MIMALLOC_CONSTINIT_TLS=1)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        # MSVC also provides a dedicated switch; all mimalloc TLS is constant
        # initialized. Keep the switch private to the allocator, never Perlin.
        target_compile_options(${target} PRIVATE /Zc:tlsGuards-)
    endif()
    message(STATUS "Perlin: mimalloc uses constant-initialized Windows TLS")
endfunction()
