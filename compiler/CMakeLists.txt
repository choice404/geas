# The geas compiler, written in C++23. One binary, geas, built from
# compiler/src with no exceptions and no RTTI, errors travel as
# std::expected values instead. GEAS_SANITIZE turns on ASan and UBSan for
# the whole build, the gate the front end and codegen suites run under
# before a change lands
cmake_minimum_required(VERSION 3.28)
project(geas LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

option(GEAS_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_executable(geas
    src/main.cpp
    src/source.cpp
    src/utf8.cpp
    src/escape.cpp
    src/diagnostics.cpp
    src/token.cpp
    src/vocabulary.cpp
    src/duration.cpp
    src/size.cpp
    src/magnitude.cpp
    src/lexer.cpp
    src/lexnumber.cpp
    src/lexdump.cpp
    src/fmtatom.cpp
    src/fmtspace.cpp
    src/fmtlayout.cpp
    src/fmtfold.cpp
    src/fmt.cpp
    src/fmtcommand.cpp
    src/docfacts.cpp
    src/doccontract.cpp
    src/docprogram.cpp
    src/docmarkdown.cpp
    src/docmarkdowncontract.cpp
    src/docmarkdownhost.cpp
    src/docjson.cpp
    src/doccommand.cpp
    src/json.cpp
    src/jsonwrite.cpp
    src/lsptransport.cpp
    src/lsptext.cpp
    src/lspserver.cpp
    src/lspdocuments.cpp
    src/lspdiagnose.cpp
    src/lspsymbols.cpp
    src/lspchange.cpp
    src/lspnavigate.cpp
    src/lspreferences.cpp
    src/lspscan.cpp
    src/lspscanquery.cpp
    src/lsppatch.cpp
    src/lspcomplete.cpp
    src/lspcompleteitems.cpp
    src/lspcompleteplace.cpp
    src/lspcompletescope.cpp
    src/lspcompletemember.cpp
    src/lspcompleteimport.cpp
    src/lspsignature.cpp
    src/lspsignatureof.cpp
    src/lspsignaturejson.cpp
    src/lsprename.cpp
    src/lsprenamecheck.cpp
    src/lspworkspace.cpp
    src/navtokens.cpp
    src/navdecls.cpp
    src/navmembers.cpp
    src/navwalk.cpp
    src/navexpr.cpp
    src/navarms.cpp
    src/navindex.cpp
    src/ast.cpp
    src/parser.cpp
    src/parseitem.cpp
    src/parsemember.cpp
    src/parsereq.cpp
    src/parseworkflow.cpp
    src/parsetype.cpp
    src/parseexpr.cpp
    src/parseprimary.cpp
    src/parsematch.cpp
    src/parsestmt.cpp
    src/parselane.cpp
    src/astdumper.cpp
    src/astdump.cpp
    src/astdumpmember.cpp
    src/astdumpworkflow.cpp
    src/astdumpexpr.cpp
    src/astdumpstmt.cpp
    src/loader.cpp
    src/types.cpp
    src/checkattrs.cpp
    src/resolve.cpp
    src/resolved.cpp
    src/lower.cpp
    src/sigs.cpp
    src/checker.cpp
    src/checkrun.cpp
    src/checkreturn.cpp
    src/astwalk.cpp
    src/checkstmt.cpp
    src/checkassign.cpp
    src/checkexpr.cpp
    src/checkctor.cpp
    src/checkcall.cpp
    src/checkinstance.cpp
    src/checkstore.cpp
    src/checkmatch.cpp
    src/checkcourse.cpp
    src/checklane.cpp
    src/course.cpp
    src/courseexpr.cpp
    src/coursestmt.cpp
    src/courselane.cpp
    src/coursedump.cpp
    src/checkterms.cpp
    src/checkworkflow.cpp
    src/checkamends.cpp
    src/checkamendcourse.cpp
    src/amendshape.cpp
    src/amenddiff.cpp
    src/amendmap.cpp
    src/typecode.cpp
    src/reqsolve.cpp
    src/reqsat.cpp
    src/reqselftest.cpp
    src/hash.cpp
    src/shape.cpp
    src/shaperecord.cpp
    src/layout.cpp
    src/layoutcode.cpp
    src/check.cpp
    src/emittext.cpp
    src/ir.cpp
    src/irbuild.cpp
    src/strbody.cpp
    src/lowered.cpp
    src/lowerbody.cpp
    src/lowerexpr.cpp
    src/lowervalue.cpp
    src/lowercall.cpp
    src/lowerstore.cpp
    src/lowermatch.cpp
    src/lowerstmt.cpp
    src/lowerplace.cpp
    src/lowercourse.cpp
    src/lowercoursestep.cpp
    src/irbuildcontract.cpp
    src/irbuildreq.cpp
    src/irlookup.cpp
    src/irdump.cpp
    src/irdumpdesc.cpp
    src/irdumpbody.cpp
    src/irdumplowered.cpp
    src/irdumploweredstmt.cpp
    src/irdumpcourseops.cpp
    src/emitc.cpp
    src/emitconst.cpp
    src/emitunread.cpp
    src/emitmodule.cpp
    src/emitdesc.cpp
    src/emitflow.cpp
    src/emitremedy.cpp
    src/emitreq.cpp
    src/emitstmt.cpp
    src/emitassign.cpp
    src/emitexpr.cpp
    src/emitarith.cpp
    src/emitvalue.cpp
    src/emitcall.cpp
    src/emitpledgevalue.cpp
    src/emitstore.cpp
    src/emitstorequery.cpp
    src/emitmatch.cpp
    src/emitcourse.cpp
    src/emitamends.cpp
    src/emittypes.cpp
    src/typetable.cpp
    src/smallest.cpp
    src/typedump.cpp
    src/emitcoursestep.cpp
    src/emitcourselane.cpp
    src/emitcoursematch.cpp
    src/emitheader.cpp
    src/emitbin.cpp
    src/emitproto.cpp
    src/emitprotosignal.cpp
    src/emitprototype.cpp
    src/emitprotodecl.cpp
    src/emitprotomsg.cpp
    src/emitprotonames.cpp
    src/emitsession.cpp
    src/emitsessionend.cpp
    src/build.cpp
    src/record.cpp
)

target_compile_options(geas PRIVATE
    -Wall -Wextra -Wpedantic
    -fno-exceptions -fno-rtti
)

if(GEAS_SANITIZE)
    target_compile_options(geas PRIVATE
        -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all
    )
    target_link_options(geas PRIVATE -fsanitize=address,undefined)
endif()
