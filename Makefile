#
#    File:   Makefile
#    Author: ***PSI***
#    Date:   Mon Jul 19 20:29:04 1999
#
#    Description:
#       This is the GNU makefile for Psil.
#
#    Copyright (c) 1999-2019 Joseph J. Mankoski ***PSI***
#


# Define variables.


SRCDIR = .
OBJDIR = .
BINDIR = .

DEBUG = 0

ifeq ($(PLAT),iPAQ)

CC = agcc
CXX = ag++
AR = aar
RANLIB = aranlib
LD = ald

#CFLAGS = -Wall -g -DDEBUG=$(DEBUG) -fPIC -fsigned-char -mcpu=strongarm -O3 -DiPAQ
CFLAGS = -Wall -DDEBUG=$(DEBUG) -fomit-frame-pointer -fPIC -fsigned-char -mcpu=strongarm -O3 -DiPAQ

else

BASE_CFLAGS = -Wall -g -DDEBUG=$(DEBUG)
#BASE_CFLAGS = -Wall -g -DDEBUG=$(DEBUG) -DFLONUM_IS_DOUBLE
CFLAGS = $(BASE_CFLAGS) -O3

endif

# Bignum backend selection.  Default is the hand-rolled implementation
# (no extra flags).  Set BIGNUM_USES_GMP=1 to wrap libgmp's mpz_t instead;
# this requires the GMP headers and -lgmp at link time.
ifeq ($(BIGNUM_USES_GMP),1)
CFLAGS += -DBIGNUM_USES_GMP
LDLIBS += -lgmp
endif

CXXFLAGS = $(CFLAGS)

HEADERS = $(SRCDIR)/Psil.h \
	  $(SRCDIR)/PsilTypes.h

SOURCES = $(SRCDIR)/Bignum.cpp \
	  $(SRCDIR)/Command.cpp \
	  $(SRCDIR)/Environment.cpp \
	  $(SRCDIR)/Error.cpp \
	  $(SRCDIR)/Evaluator.cpp \
	  $(SRCDIR)/Primitives.cpp \
	  $(SRCDIR)/Printer.cpp \
	  $(SRCDIR)/Psil.cpp \
	  $(SRCDIR)/Reader.cpp \
	  $(SRCDIR)/Stack.cpp

OBJECTS = $(SOURCES:$(SRCDIR)/%.cpp=$(OBJDIR)/%.o)

PROGRAMS = psil


# Define targets.


all:	$(PROGRAMS)

gdb:
	$(MAKE) "CFLAGS=$(BASE_CFLAGS)"

$(PROGRAMS):	$(OBJECTS)
	$(LINK.cc) -o $@ $^ $(LDLIBS)

$(OBJECTS):	$(HEADERS)

test:	$(PROGRAMS)
	@./psil testforms 2>&1 | diff psil-testforms.out - \
	  && echo "PASS  testforms"
	@./psil testforms-features 2>&1 | diff psil-testforms-features.out - \
	  && echo "PASS  testforms-features"
	@./psil testforms-define 2> .define.tmp.err \
	  | sed 's/0x[0-9a-fA-F][0-9a-fA-F]*/0xADDR/g' \
	  | diff psil-testforms-define.out - \
	  && diff psil-testforms-define.err .define.tmp.err \
	  && rm -f .define.tmp.err \
	  && echo "PASS  testforms-define"
	@./psil testforms-bignum 2>&1 | diff psil-testforms-bignum.out - \
	  && echo "PASS  testforms-bignum"

clean:
	$(RM) $(OBJECTS) .define.tmp.err

cleanest:	clean
	$(RM) $(PROGRAMS)

pdf:
	enscript -2Grh README.md Makefile *.h *.cpp -o - | ps2pdf - > Psil.`date +%d%h%y | sed "s/^0//"`.pdf

tags:
	etags $(SOURCES) $(SOURCES)

# (Only needed for old GNU "make" versions.)
%.o:	%.cpp
	$(COMPILE.cc) -o $@ $<
