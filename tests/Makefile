# Moe-AI tests, built on Haiku with the sources of ../source:
#   make -C tests            builds unit_tests and voice_replay
#   make -C tests check      builds and runs unit_tests
# voice_replay asks the real model, with the real settings: see README.

SOURCE   := ../source
H        := /boot/system/develop/headers/private
CXX      ?= g++
CXXFLAGS ?= -O2
CXXFLAGS += -Wall -Wno-multichar -I$(SOURCE) -I$(H)/interface -I$(H)/app \
            -I$(H)/netservices2 -I$(H)/shared -I$(H)/device
LIBS     := -lbe -ltracker -ltranslation -lz -llocalestub -lshared \
            -lnetwork -lbnetapi -lnetservices2 -lmedia -lstdc++

SRCS     := $(filter-out $(SOURCE)/MoeApplication.cpp, \
              $(wildcard $(SOURCE)/*.cpp))
OBJS     := $(patsubst $(SOURCE)/%.cpp,objects/%.o,$(SRCS))

all: unit_tests voice_replay

objects/%.o: $(SOURCE)/%.cpp
	@mkdir -p objects
	$(CXX) -c $(CXXFLAGS) -o $@ $<

objects/%.o: %.cpp
	@mkdir -p objects
	$(CXX) -c $(CXXFLAGS) -o $@ $<

unit_tests: objects/unit_tests.o $(OBJS)
	$(CXX) -o $@ $^ $(LIBS)

voice_replay: objects/voice_replay.o $(OBJS)
	$(CXX) -o $@ $^ $(LIBS)

check: unit_tests
	./unit_tests

clean:
	rm -rf objects unit_tests voice_replay

.PHONY: all check clean
