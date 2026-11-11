#pragma once

#include <cstdint>

namespace redsquirrel
{
	// Ids laid out like APACE's Process Manager (ID_Type.h), so the node editor sees the same packing:
	// a node id is unique in its flow (Start = 1, End = 2, other nodes from 3), a pin id is 1..127 on
	// its node, a flow-wide pin id is (pin << 24) | node with output pins shifted by 0x80, and a link
	// id is (source pin << 32) | target pin.
	using NodeId = std::uint32_t;
	using PinId = std::uint8_t;

	constexpr NodeId kStartNodeId = 1;
	constexpr NodeId kEndNodeId = 2;
	constexpr NodeId kFirstCustomNodeId = 3;
	constexpr PinId kPin1 = 1;
	constexpr PinId kPin2 = 2;
	// Not a pin a node draws: a result on kNoPin ends that pass without following any link (a Join waiting for the
	// other branches). kErrorPin is the "on error" output every node may link (Try/Catch): a failed step follows it
	// instead of pausing the run.
	constexpr PinId kNoPin = 0;
	constexpr PinId kErrorPin = 127;

	constexpr std::uint32_t InputPinKey(NodeId node, PinId pin)
	{
		return ((static_cast<std::uint32_t>(pin) << 24) | node);
	}

	constexpr std::uint32_t OutputPinKey(NodeId node, PinId pin)
	{
		return ((static_cast<std::uint32_t>(pin + 0x80) << 24) | node);
	}

	constexpr std::uint64_t LinkKey(NodeId source, PinId outputPin, NodeId target, PinId inputPin)
	{
		return ((static_cast<std::uint64_t>(OutputPinKey(source, outputPin)) << 32) | InputPinKey(target, inputPin));
	}
}
