// Functions defined inside non-template classes in these interfaces are marked inline: in a named module they
// aren't implicitly, so a Windows DLL build would need to export each one.
export module flight;

export import :job;
export import :scheduler;
export import :sync;
export import :task;
export import :when_all;
