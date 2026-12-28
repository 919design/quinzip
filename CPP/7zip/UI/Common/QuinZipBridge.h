#pragma once

#include <windows.h>
#include <stdint.h>

namespace QuinZipBridge {

enum Kind : uint32_t { Progress = 1, Report, Password, Overwrite, Memory, Reply };
enum Answer : uint32_t { Cancel, Accept, Replace, ReplaceAll, Skip, SkipAll, Rename };
const DWORD MaxText = 16384;
const wchar_t Switch[] = L"-qz-ui";

struct Packet
{
  uint64_t completed;
  uint64_t total;
  uint32_t kind;
  uint32_t length;
};

inline bool Transfer(HANDLE pipe, void *buffer, DWORD size, bool write)
{
  char *next = static_cast<char *>(buffer);
  while (size)
  {
    DWORD count = 0;
    const BOOL ok = write ? WriteFile(pipe, next, size, &count, NULL)
                          : ReadFile(pipe, next, size, &count, NULL);
    if (!ok || !count)
      return false;
    size -= count;
    next += count;
  }
  return true;
}

inline bool Send(HANDLE pipe, Kind kind, const wchar_t *text, uint64_t completed = 0, uint64_t total = 0)
{
  const size_t length = text ? wcslen(text) : 0;
  Packet packet = { completed, total, kind, static_cast<uint32_t>(length < MaxText ? length : MaxText - 1) };
  return Transfer(pipe, &packet, sizeof(packet), true)
      && Transfer(pipe, const_cast<wchar_t *>(text), packet.length * sizeof(wchar_t), true);
}

inline bool Receive(HANDLE pipe, Packet &packet, wchar_t *buffer)
{
  if (!Transfer(pipe, &packet, sizeof(packet), false) || packet.length >= MaxText)
    return false;
  if (!Transfer(pipe, buffer, packet.length * sizeof(wchar_t), false))
    return false;
  buffer[packet.length] = 0;
  return true;
}

class Worker
{
  HANDLE _commands;
  HANDLE _messages;
  HANDLE _cancel;
  CRITICAL_SECTION _writeLock;
  bool _enabled;
public:
  Worker() : _commands(NULL), _messages(NULL), _cancel(NULL), _enabled(false)
  {
    InitializeCriticalSection(&_writeLock);
  }
  ~Worker() { DeleteCriticalSection(&_writeLock); }
  bool Enable()
  {
    _commands = GetStdHandle(STD_INPUT_HANDLE);
    _messages = GetStdHandle(STD_OUTPUT_HANDLE);
    _cancel = GetStdHandle(STD_ERROR_HANDLE);
    _enabled = GetFileType(_commands) == FILE_TYPE_PIPE && GetFileType(_messages) == FILE_TYPE_PIPE
        && WaitForSingleObject(_cancel, 0) != WAIT_FAILED;
    if (_enabled)
    {
      SetHandleInformation(_commands, HANDLE_FLAG_INHERIT, 0);
      SetHandleInformation(_messages, HANDLE_FLAG_INHERIT, 0);
      SetHandleInformation(_cancel, HANDLE_FLAG_INHERIT, 0);
    }
    return _enabled;
  }
  bool Enabled() const { return _enabled; }
  bool Canceled() const { return WaitForSingleObject(_cancel, 0) == WAIT_OBJECT_0; }
  bool Post(Kind kind, const wchar_t *text, uint64_t completed = 0, uint64_t total = 0)
  {
    EnterCriticalSection(&_writeLock);
    const bool ok = Send(_messages, kind, text, completed, total);
    LeaveCriticalSection(&_writeLock);
    return ok;
  }
  Answer Ask(Kind kind, const wchar_t *text, wchar_t *response, uint64_t completed = 0, uint64_t total = 0)
  {
    if (Canceled() || !Post(kind, text, completed, total))
      return Cancel;
    Packet packet;
    if (!Receive(_commands, packet, response) || packet.kind != Reply || packet.completed > Rename)
      return Cancel;
    return static_cast<Answer>(packet.completed);
  }
};

inline Worker &Session()
{
  static Worker worker;
  return worker;
}

}
