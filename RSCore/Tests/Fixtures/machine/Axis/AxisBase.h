#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "AxisCommands.h"

namespace machine
{
	struct AxisStatus
	{
		double cmdTargetPos = 0.0;   // a copy for the GUI, same name as the axis member
		bool homed = false;
	};

	class AxisBase
	{
	public:
		virtual ~AxisBase();

		void Init();
		bool StartAbs(const AxisCmd::Abs& command);
		bool StartRel(const AxisCmd::Rel& command);
		bool Stop();
		bool Retrigger(const AxisCmd::Abs& command);
		virtual void Reset();
		virtual void SetHomingIsDone(bool done = true);
		virtual std::string GetType() const = 0;
		double GetCmdTargetPos() const { return cmdTargetPos; }
		AxisStatus PublishStatus() const;

	protected:
		virtual bool CmdStartAbs(const AxisCmd::Abs& command) = 0;
		virtual bool CmdRetrigger(const AxisCmd::Abs& command);

	private:
		bool StartCommand(const AxisCommand& command);
		bool TryStartCommand(const AxisCommand& command);
		bool TryRetrigger(const AxisCmd::Abs& command);
		void WorkerThread();
		void Execute(const AxisCommand& command);

		std::atomic<double> cmdTargetPos{ 0.0 };
		std::mutex cmdMtx;
		std::condition_variable workerWake;
		std::optional<AxisCommand> activeCmd;
		std::thread worker;
		bool homingDone = false;
	};
}
