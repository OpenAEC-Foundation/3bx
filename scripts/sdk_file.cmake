# Resolve a symlink so the exporter can inspect its target's filesystem type.
if(DEFINED LINK)
    file(REAL_PATH "${LINK}" resolved)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E echo_append "${resolved}"
                    COMMAND_ERROR_IS_FATAL ANY)
    return()
endif()

# CMake's raw archive format compresses a single byte stream without a tar header.
# Hash the same snapshot used for compression, even if a build changes the source.
file(COPY_FILE "${SOURCE}" "${STAGE}/input")
file(SHA256 "${STAGE}/input" digest)
file(WRITE "${STAGE}/digest" "${digest}")
file(ARCHIVE_CREATE OUTPUT "${OUTPUT}" PATHS "${STAGE}/input"
     FORMAT raw COMPRESSION GZip COMPRESSION_LEVEL 9)
