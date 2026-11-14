#pragma once

// The edits the flow editor makes on a flow, checked before they are made (the refused ones come back with a short
// reason), and an undo stack of saved snapshots. The flow stays in the file format the library and the runner read: an
// edit only changes nodes and their links, so a snapshot is the flow's own XML.

#include <cstddef>
#include <set>
#include <string>
#include <vector>

#include "RedSquirrelFlowGraph.h"

namespace redsquirrel
{
	// One link: from an output pin of `source` to an input pin of `target`.
	struct LinkRef
	{
		NodeId source = 0;
		PinId outputPin = kPin1;
		NodeId target = 0;
		PinId inputPin = kPin1;

		bool operator==(const LinkRef&) const = default;
	};

	// A node whose inputs stand for one way in each (Merge, Join): every input pin takes one link.
	bool OneLinkPerInput(const FlowNode& node);
	// A node a loop can be left by: it chooses between two or more outputs (a decision, an approval, a loop step). A
	// Parallel runs all of its branches, so it does not count.
	bool CanLeaveLoop(const FlowNode& node);

	// Why the editor does not make this link, empty when it may: an unknown node or pin, a link that is there already, a
	// second link into an input that takes one (Merge, Join) or onto a Parallel's branch, an on-error link into a Join,
	// and a loop no step can leave. `ignore` is a link that goes away with this one (the link being moved).
	std::string CheckLink(const FlowGraph& flow, const LinkRef& link, const LinkRef* ignore = nullptr);
	std::string AddLink(FlowGraph& flow, const LinkRef& link);   // CheckLink, then the link; the reason when refused
	bool RemoveLink(FlowGraph& flow, const LinkRef& link);
	// Moves a link: `to` is the same link with another target (or input) or another source (or output). Empty when it
	// moved; refused, the old link stays as it was.
	std::string MoveLink(FlowGraph& flow, const LinkRef& from, const LinkRef& to);
	// Removes the nodes and every link to and from them; Start and End stay. How many went.
	std::size_t RemoveNodes(FlowGraph& flow, const std::set<NodeId>& ids);

	std::vector<LinkRef> Links(const FlowGraph& flow);                                      // every link, by source
	std::vector<LinkRef> LinksInto(const FlowGraph& flow, NodeId target, PinId inputPin);   // into one input pin
	std::vector<LinkRef> LinksFrom(const FlowGraph& flow, NodeId source, PinId outputPin);  // out of one output pin
	// The input a new link into `target` goes to when dropped on `wanted`: that pin, or for a node with one link per
	// input the first free one when `wanted` is taken (0 when every input is taken).
	PinId FreeInput(const FlowGraph& flow, NodeId target, PinId wanted);

	// A step added with no link goes into the main path: between the step that leads into End and End, or between Start and
	// End when nothing leads there yet. A step that has links already, or no pins, stays as it is. Empty, or why not.
	std::string AppendBeforeEnd(FlowGraph& flow, NodeId node);
	// Makes `producer` run before `consumer` (a data wire from one to the other needs it): when no path of links leads from
	// producer to consumer, producer moves to just before consumer. Only plain one-in, one-out steps move; empty, or why not.
	std::string OrderBefore(FlowGraph& flow, NodeId producer, NodeId consumer);

	// Makes `flow` hold what `other` holds (its nodes, links, name, description, section, tags and stage) while `flow`
	// stays the same object, so the editor's pointers to it stay good. Both use the same registry.
	void ReplaceContent(FlowGraph& flow, const FlowGraph& other);

	// Undo and redo for the editor: a snapshot of the flow's XML per edit, at most `depth` of them.
	class FlowUndo
	{
	public:
		explicit FlowUndo(std::size_t depth = 50) : depth(depth) {}

		void Reset(const FlowGraph& flow);    // a flow opened: nothing to undo, it is the base
		bool Commit(const FlowGraph& flow);   // after an edit: the state before it can be undone; false when nothing changed
		bool Undo(FlowGraph& flow);
		bool Redo(FlowGraph& flow);
		bool CanUndo() const { return !undo.empty(); }
		bool CanRedo() const { return !redo.empty(); }
		std::size_t UndoDepth() const { return undo.size(); }

	private:
		bool Restore(FlowGraph& flow, const std::string& xml);

		std::size_t depth;
		std::string current;
		std::vector<std::string> undo;
		std::vector<std::string> redo;
	};
}
