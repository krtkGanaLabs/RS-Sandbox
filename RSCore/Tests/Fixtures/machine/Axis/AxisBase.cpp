#include "AxisBase.h"

#include "../Common/Macros.h"

namespace machine
{
	namespace
	{
		// The target a command moves to, if it moves.
		std::optional<double> TargetOf(const AxisCommand& command, double current)
		{
			if (const auto* absolute = std::get_if<AxisCmd::Abs>(&command))
				return absolute->pos;
			if (const auto* relative = std::get_if<AxisCmd::Rel>(&command))
				return (current + relative->dist);
			return std::nullopt;
		}
	}

	AxisBase::~AxisBase()
	{
		if (worker.joinable())
			worker.join();
	}

	void AxisBase::Init()
	{
		worker = CREATE_THREAD(WorkerThread);
	}

	bool AxisBase::StartAbs(const AxisCmd::Abs& command)
	{
		return StartCommand(command);
	}

	bool AxisBase::StartRel(const AxisCmd::Rel& command)
	{
		return StartCommand(command);
	}

	bool AxisBase::Stop()
	{
		return StartCommand(AxisCmd::Stop{});
	}

	bool AxisBase::StartCommand(const AxisCommand& command)
	{
		return TryStartCommand(command);
	}

	// Only queues the command; the worker thread executes it.
	bool AxisBase::TryStartCommand(const AxisCommand& command)
	{
		std::scoped_lock lock(cmdMtx);
		if (const std::optional<double> target = TargetOf(command, cmdTargetPos))
			cmdTargetPos = *target;
		activeCmd = command;
		workerWake.notify_one();
		return true;
	}

	void AxisBase::WorkerThread()
	{
		std::unique_lock lock(cmdMtx);
		workerWake.wait(lock, [this] { return activeCmd.has_value(); });
		const AxisCommand command = *activeCmd;
		activeCmd.reset();
		lock.unlock();
		Execute(command);
	}

	void AxisBase::Execute(const AxisCommand& command)
	{
		if (const auto* absolute = std::get_if<AxisCmd::Abs>(&command))
		{
			const bool done = CmdStartAbs(*absolute);
			if (absolute->done)
				absolute->done(done);
		}
	}

	bool AxisBase::Retrigger(const AxisCmd::Abs& command)
	{
		if (!TryRetrigger(command))
		{
			LOG_INFO("retrigger rejected");
			return false;
		}
		return true;
	}

	bool AxisBase::TryRetrigger(const AxisCmd::Abs& command)
	{
		std::scoped_lock lock(cmdMtx);
		const bool sent = CmdRetrigger(command);
		if (sent)
			cmdTargetPos = command.pos;
		return sent;
	}

	bool AxisBase::CmdRetrigger(const AxisCmd::Abs& command)
	{
		return command.retriggerable;   // only simulated axes retrigger in the base
	}

	void AxisBase::Reset()
	{
		SetHomingIsDone(false);
	}

	void AxisBase::SetHomingIsDone(bool done)
	{
		homingDone = done;
	}

	AxisStatus AxisBase::PublishStatus() const
	{
		AxisStatus status;
		status.cmdTargetPos = cmdTargetPos;
		status.homed = homingDone;
		return status;
	}
}
