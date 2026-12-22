enable_language(C)
nplx_add_port(MimeTools MimeTools.cpp upstream/b64.cpp upstream/qp.cpp upstream/url.cpp upstream/saml.cpp upstream/tinflate.c
    upstream/b64.h upstream/qp.h upstream/url.h upstream/saml.h upstream/tinf.h)
target_include_directories(MimeTools PRIVATE upstream)
