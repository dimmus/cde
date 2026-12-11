MAINTAINERCLEANFILES = Makefile.in

include $(top_srcdir)/build-aux/cde-libs.am

bin_PROGRAMS = tttrace

tttrace_CXXFLAGS = $(CDE_CXXFLAGS) -I$(srcdir)/../../lib

tttrace_LDADD = $(LIBTT) $(TIRPCLIB)

tttrace_SOURCES = tttrace.C tttrace_objs.C
