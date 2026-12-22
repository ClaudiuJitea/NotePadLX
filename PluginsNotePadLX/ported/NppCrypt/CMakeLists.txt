# NppCrypt: upstream's crypto engine (upstream/: crypt, crypt_help, cryptheader, preferences, bcrypt, scrypt, keccak,
# tinyxml2) on its bundled Crypto++ 8.0, with the plugin and its dialogs rewritten in Qt (src/)
set(_cpp_dir ${CMAKE_CURRENT_SOURCE_DIR}/upstream/cryptopp)
file(GLOB _cpp_all RELATIVE ${_cpp_dir} ${_cpp_dir}/*.cpp)
set(_cpp_skip pch.cpp simple.cpp winpipes.cpp cryptlib_bds.cpp adhoc.cpp test.cpp bench1.cpp bench2.cpp bench3.cpp
	datatest.cpp dlltest.cpp fipsalgt.cpp regtest1.cpp regtest2.cpp regtest3.cpp regtest4.cpp)
foreach(_n RANGE 0 10)
	list(APPEND _cpp_skip validat${_n}.cpp)
endforeach()
list(REMOVE_ITEM _cpp_all ${_cpp_skip})
list(TRANSFORM _cpp_all PREPEND ${_cpp_dir}/)
add_library(nppcrypt_cryptopp STATIC ${_cpp_all})
set_target_properties(nppcrypt_cryptopp PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden)
target_compile_options(nppcrypt_cryptopp PRIVATE -w)
target_compile_definitions(nppcrypt_cryptopp PUBLIC NDEBUG)
# the instruction-set files of its GNUmakefile, on x86-64
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
	foreach(_f aria cham keccak lea simeck simon128 speck128)
		set_source_files_properties(${_cpp_dir}/${_f}_simd.cpp PROPERTIES COMPILE_OPTIONS "-mssse3")
	endforeach()
	foreach(_f blake2s blake2b simon64 speck64)
		set_source_files_properties(${_cpp_dir}/${_f}_simd.cpp PROPERTIES COMPILE_OPTIONS "-msse4.1")
	endforeach()
	set_source_files_properties(${_cpp_dir}/chacha_simd.cpp ${_cpp_dir}/donna_sse.cpp ${_cpp_dir}/sse_simd.cpp PROPERTIES COMPILE_OPTIONS "-msse2")
	set_source_files_properties(${_cpp_dir}/chacha_avx.cpp PROPERTIES COMPILE_OPTIONS "-mavx2")
	set_source_files_properties(${_cpp_dir}/crc_simd.cpp PROPERTIES COMPILE_OPTIONS "-msse4.2")
	set_source_files_properties(${_cpp_dir}/gcm_simd.cpp PROPERTIES COMPILE_OPTIONS "-mssse3;-mpclmul")
	set_source_files_properties(${_cpp_dir}/gf2n_simd.cpp PROPERTIES COMPILE_OPTIONS "-mpclmul")
	set_source_files_properties(${_cpp_dir}/rijndael_simd.cpp PROPERTIES COMPILE_OPTIONS "-msse4.1;-maes")
	set_source_files_properties(${_cpp_dir}/sm4_simd.cpp PROPERTIES COMPILE_OPTIONS "-mssse3;-maes")
	set_source_files_properties(${_cpp_dir}/sha_simd.cpp ${_cpp_dir}/shacal2_simd.cpp PROPERTIES COMPILE_OPTIONS "-msse4.2;-msha")
endif()

# the engine: upstream's own files (-w) and its bundled bcrypt, scrypt, keccak and tinyxml2
set(_up ${CMAKE_CURRENT_SOURCE_DIR}/upstream)
set(_engine ${_up}/crypt.cpp ${_up}/crypt_help.cpp ${_up}/cryptheader.cpp ${_up}/exception.cpp ${_up}/preferences.cpp
	${_up}/bcrypt/crypt_blowfish.cpp ${_up}/keccak/KeccakF-1600-inplace32BI.cpp ${_up}/keccak/KeccakHash.cpp
	${_up}/keccak/KeccakSponge.cpp ${_up}/tinyxml2/tinyxml2.cpp ${_up}/scrypt/cpusupport_x86_aesni.c
	${_up}/scrypt/cpusupport_x86_sse2.c ${_up}/scrypt/crypto_scrypt.c ${_up}/scrypt/crypto_scrypt_smix.c
	${_up}/scrypt/crypto_scrypt_smix_sse2.c ${_up}/scrypt/insecure_memzero.c ${_up}/scrypt/sha256.c ${_up}/scrypt/warnp.c)
nplx_add_port(NppCrypt src/NppCrypt.cpp src/Dialogs.cpp src/Common.cpp ${_engine})
target_include_directories(NppCrypt PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
# SYSTEM: upstream's headers keep their style without warnings in the Qt files
target_include_directories(NppCrypt SYSTEM PRIVATE ${_up})
# -fno-strict-aliasing: scrypt's smix (and the other bundled C code) type-puns; at -O3 its self-test failed and aborted
set_source_files_properties(${_engine} PROPERTIES COMPILE_OPTIONS "-w;-fno-strict-aliasing")
# "unix" is a predefined macro of the GNU dialects, and an EOL value of the engine
target_compile_options(NppCrypt PRIVATE -Uunix)
target_compile_options(nppcrypt_cryptopp PRIVATE -Uunix)
target_link_libraries(NppCrypt PRIVATE nppcrypt_cryptopp)
nplx_port_files(NppCrypt LICENSE README.md)
