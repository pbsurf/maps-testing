# gdb script (stalldump.sh): one line per UrlClient request (active tasks and queued requests) and Platform
#  callback count, via libstdc++ pretty printers
import gdb

def children(val):
    return [v for _, v in gdb.default_visualizer(val).children()]

uc = gdb.parse_and_eval("*((Tangram::LinuxPlatform*)MapsApp::platform)->m_urlClient")
print("activeTasks %d" % int(uc["m_activeTasks"]))
for t in children(uc["m_tasks"]):
    rq = t["request"]
    print("task active=%d canceled=%d received=%s id=%d prio=%d %s" % (int(t["active"]), int(t["canceled"]),
          str(t["received"]).split("{")[-1].strip(" }"),  # "std::atomic<unsigned long> = { N }"
          int(rq["id"]), int(rq["options"]["priority"]), rq["url"].format_string().strip('"')))
for rq in children(uc["m_requests"]):
    print("queued id=%d prio=%d %s" % (int(rq["id"]), int(rq["options"]["priority"]), rq["url"].format_string().strip('"')))
cbs = gdb.parse_and_eval("((Tangram::LinuxPlatform*)MapsApp::platform)->m_urlCallbacks")
print("platform urlCallbacks %d" % len(children(cbs)))
