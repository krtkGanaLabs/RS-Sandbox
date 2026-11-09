// Test data: the shape of APACEApp/src/remotecontrol/RemoteControlDomain.cpp, not its content.
// visu.solo is missing and io.set is new, so the sync test sees both kinds of drift.

void ApaceRemoteControlRegisterDomainVerbs()
{
    ApaceRemoteControlRegisterVerb("nodes.list", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.links", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.rects", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.select", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.copy", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.add", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.delete", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.connect", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.move", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.paste", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.group", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.undo", &Verb, false);
    ApaceRemoteControlRegisterVerb("nodes.redo", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.list", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.refs", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.peek", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.export", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.open", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.delete", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.reset", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.import", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.pause", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.empty", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.start", &Verb, false);
    ApaceRemoteControlRegisterVerb("process.continue", &Verb, false);
    ApaceRemoteControlRegisterVerb("axes.list", &Verb, false);
    ApaceRemoteControlRegisterVerb("axes.cmd", &Verb, false);
    ApaceRemoteControlRegisterVerb("axes.move", &Verb, false);
    ApaceRemoteControlRegisterVerb("multiaxis.list", &Verb, false);
    ApaceRemoteControlRegisterVerb("multiaxis.info", &Verb, false);
    ApaceRemoteControlRegisterVerb("multiaxis.debuglog", &Verb, false);
    ApaceRemoteControlRegisterVerb("multiaxis.syncstart", &Verb, false);
    ApaceRemoteControlRegisterVerb("multiaxis.move", &Verb, false);
    ApaceRemoteControlRegisterVerb("config.list", &Verb, false);
    ApaceRemoteControlRegisterVerb("config.load", &Verb, false);
    ApaceRemoteControlRegisterVerb("config.reload", &Verb, false);
    ApaceRemoteControlRegisterVerb("log.file", &Verb, false);
    ApaceRemoteControlRegisterVerb("log.level", &Verb, false);
    ApaceRemoteControlRegisterVerb("sim.speed", &Verb, false);
    ApaceRemoteControlRegisterVerb("graph.info", &Verb, false);
    ApaceRemoteControlRegisterVerb("graph.problems", &Verb, false);
    ApaceRemoteControlRegisterVerb("visu.list", &Verb, false);
    ApaceRemoteControlRegisterVerb("visu.cameras", &Verb, false);
    ApaceRemoteControlRegisterVerb("visu.shot", &Verb, false);
    ApaceRemoteControlRegisterVerb("visu.show", &Verb, false);
    ApaceRemoteControlRegisterVerb("visu.hide", &Verb, false);
    ApaceRemoteControlRegisterVerb("visu.camera", &Verb, false);
    ApaceRemoteControlRegisterVerb("io.set", &Verb, false);
}
