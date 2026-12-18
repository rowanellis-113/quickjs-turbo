# Apple ranlib may update the archive index during installation. Keep the
# original build receipt intact and bind the SDK receipt to the installed file.
set(_qjs_receipt_code
    [=[
    set(_libdir "@CMAKE_INSTALL_LIBDIR@")
    set(_docdir "@CMAKE_INSTALL_DOCDIR@")
    foreach(_dir IN ITEMS _libdir _docdir)
        if(NOT IS_ABSOLUTE "${${_dir}}")
            set(${_dir} "${CMAKE_INSTALL_PREFIX}/${${_dir}}")
        endif()
    endforeach()
    file(READ "@CMAKE_CURRENT_BINARY_DIR@/BUILD.json" _receipt)
    string(JSON _build_hash GET "${_receipt}" archive_sha256)
    file(SHA256 "$ENV{DESTDIR}${_libdir}/$<TARGET_FILE_NAME:qjs>" _installed_hash)
    string(JSON _receipt SET "${_receipt}" build_archive_sha256 "\"${_build_hash}\"")
    string(JSON _receipt SET "${_receipt}" archive_sha256 "\"${_installed_hash}\"")
    file(WRITE "$ENV{DESTDIR}${_docdir}/BUILD.json" "${_receipt}\n")
]=])
string(CONFIGURE "${_qjs_receipt_code}" _qjs_receipt_code @ONLY)
install(CODE "${_qjs_receipt_code}")
