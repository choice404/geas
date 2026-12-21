// The lanes of a fork. Every lane is a function of its own beside the
// course function, static uint32_t k_<Contract>_course_lane_<N>(void* ctx,
// GeasCourseFrame* f), with its own dispatch switch over its own steps. The
// runtime hands a lane a frame of its own whose slots are the course's, so
// a lane reads and writes the same slots through the same f->slots and
// calls its pledges, waits, and checkpoints through the same operations. A
// lane answers GEAS_COURSE_DONE at its end, GEAS_COURSE_FIRED when a '?' in
// it fires, GEAS_COURSE_STOPPED with f->status when an operation fails, and
// GEAS_COURSE_SUSPENDED when an await, select, or sleep on its own frame is
// not ready, f->step then naming the wait it re-enters at.
//
// The fork step hands the runtime the lane table, each lane's function and
// its first and last step, and polls the way a together does: the first
// poll starts the lanes and suspends the course, and the poll after every
// lane has ended answers ready. A stopped lane's status stops the course,
// and otherwise a fired lane, named through fired, ends it the way a fired
// '?' ends a course
#include "emitc.hpp"
#include "emittext.hpp"

namespace geas {

/**
 * Emits one function per lane of the course's forks, ahead of the course
 * function that names them.
 * @params course - the course whose lanes are emitted, function - the course function's name
 * @returns {std::vector<std::string>} - the lane functions' names by lane index
 */
std::vector<std::string> CEmitter::emitCourseLanes(const IRCourse& course,
                                                   std::string_view function) {
    std::vector<std::string> names;
    for (std::size_t i = 0; i < course.lanes.size(); ++i) {
        const std::string name = joined(function, "_lane_", decimal(static_cast<std::int64_t>(i)));
        beginBody();
        course_ = &course.lowered;
        for (const LCourseOp& op : course.lanes[i].ops) {
            genCourseOp(op);
        }
        course_ = nullptr;
        top(joined("static uint32_t ", name, "(void* ctx, GeasCourseFrame* f) {"));
        top("    GeasContract* cc = (GeasContract*)ctx;");
        top("    (void)cc;");
        emitCourseDispatch(course.lanes[i].ops);
        out_.append(body_);
        body_.clear();
        top("}");
        top("");
        names.push_back(name);
    }
    return names;
}

// The lane table, then the poll: a status that is not GEAS_OK stops the
// course, a poll that is not ready suspends it, and a fired lane ends it
void CEmitter::genCourseFork(const LCourseStep& step) {
    if (step.fault) {
        genFault(*step.fault);
        return;
    }
    std::string lanes;
    for (const LCourseLaneRef& lane : step.lanes) {
        const std::string& name = laneFunctions_[lane.index];
        lanes.append(lanes.empty() ? "" : ", ");
        lanes.append(joined("{ ", name, ", ", decimal(lane.firstStep), ", ",
                            decimal(lane.lastStep), " }"));
    }
    const std::string count = decimal(static_cast<std::int64_t>(step.lanes.size()));
    const std::string table = freshName();
    line(joined("const GeasCourseLane ", table, "[", count, "] = { ", lanes, " };"));
    const std::string ready = genReadyFlag();
    const std::string fired = freshName();
    line(joined("uint32_t ", fired, " = UINT32_MAX;"));
    const std::string status = freshName();
    line(joined("GeasStatus ", status, " = geas_course_fork(ctx, f, ", table, ", ", count, ", &",
                ready, ", &", fired, ");"));
    returnUnlessOk(status);
    suspendUnlessReady(ready);
    line(joined("if (", fired, " != UINT32_MAX) return GEAS_COURSE_DONE;"));
}

}  // namespace geas
