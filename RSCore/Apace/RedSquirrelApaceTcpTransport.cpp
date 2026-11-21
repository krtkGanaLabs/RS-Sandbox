#include "RedSquirrelApaceSocket.h"
#include "RedSquirrelApaceTransport.h"

namespace redsquirrel
{
	namespace
	{
		class ApaceTcpTransport : public ApaceTransport
		{
		public:
			explicit ApaceTcpTransport(int listeningPort) : port(listeningPort) {}
			~ApaceTcpTransport() override { Close(); }

			ApaceReply Exchange(const std::string& line, std::chrono::milliseconds timeout) override
			{
				ApaceReply reply;
				reply.error = CheckApaceLine(line);
				if (!reply.error.empty())
					return reply;
				const apacesocket::Clock::time_point deadline = apacesocket::Clock::now() + timeout;
				if (handle == apacesocket::kNoHandle)
				{
					std::string why;
					handle = apacesocket::ConnectLoopback(port, timeout, why);
					if (handle == apacesocket::kNoHandle)
					{
						reply.error = "not connected: " + why;
						return reply;
					}
					received.clear();
				}
				if (!apacesocket::SendAll(handle, line + "\n", deadline, reply.error))
				{
					Close();
					return reply;
				}
				while (!TakeApaceReply(received, reply.text))
				{
					const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - apacesocket::Clock::now());
					const apacesocket::Received state = (left.count() > 0 && received.size() <= kApaceReplyLimit)
						? apacesocket::ReceiveSome(handle, received, left) : apacesocket::Received::Timeout;
					if (state == apacesocket::Received::Data)
						continue;
					reply.error = (received.size() > kApaceReplyLimit) ? "the reply is too long"
						: (state == apacesocket::Received::Timeout) ? "timeout" : "connection closed";
					Close();   // a late reply must not be read as the next request's answer
					return reply;
				}
				reply.arrived = true;
				return reply;
			}

			void Close() override
			{
				apacesocket::CloseHandle(handle);
				handle = apacesocket::kNoHandle;
				received.clear();
			}

		private:
			int port;
			apacesocket::Handle handle = apacesocket::kNoHandle;
			std::string received;
		};
	}

	std::unique_ptr<ApaceTransport> MakeApaceTcpTransport(int port)
	{
		return std::make_unique<ApaceTcpTransport>(port);
	}
}
