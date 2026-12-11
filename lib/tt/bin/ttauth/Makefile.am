MAINTAINERCLEANFILES = Makefile.in

include $(top_srcdir)/build-aux/cde-libs.am

bin_PROGRAMS = ttauth

ttauth_CFLAGS = $(CDE_CFLAGS) -I$(srcdir)/../../slib -I$(srcdir)/../../lib

ttauth_LDADD = $(LIBTT)

if LINUX
ttauth_LDADD += $(TIRPCLIB)
endif

ttauth_SOURCES = ttauth.c process.c
