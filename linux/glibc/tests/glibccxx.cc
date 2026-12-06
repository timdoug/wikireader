// C++ on the C33 glibc port: exceptions unwound through libstdc++ and
// libgcc_s, std::thread, thread_local with a destructor, iostreams and
// std::string. The last line is "GLIBC PASS" when every check passed.

#include <atomic>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

static int failures;

static void
check (bool ok, const std::string &what)
{
  std::cout << (ok ? "ok: " : "FAIL: ") << what << std::endl;
  if (!ok)
    failures++;
}

struct Counted
{
  static int live;
  Counted () { live++; }
  ~Counted () { live--; }
};
int Counted::live;

[[gnu::noinline]] static void
thrower (int depth)
{
  Counted c;
  if (depth == 0)
    throw std::runtime_error ("deep");
  thrower (depth - 1);
}

static std::atomic<int> destroyed;

struct PerThread
{
  int value = 5;
  ~PerThread () { destroyed++; }
};
static thread_local PerThread per_thread;

int
main ()
{
  try
    {
      thrower (20);
      check (false, "throw");
    }
  catch (const std::exception &e)
    {
      check (std::string (e.what ()) == "deep" && Counted::live == 0,
	     "exception through 21 frames, destructors run");
    }

  try
    {
      std::vector<int> v;
      check (v.at (3) == 0, "at past the end");
    }
  catch (const std::out_of_range &)
    {
      check (true, "std::out_of_range from libstdc++");
    }

  std::mutex m;
  long total = 0;
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; i++)
    threads.emplace_back ([&, i] {
      per_thread.value += i;
      for (int j = 0; j < 1000; j++)
	{
	  std::lock_guard<std::mutex> g (m);
	  total += per_thread.value;
	}
    });
  for (auto &t : threads)
    t.join ();
  check (total == 1000 * (5 + 6 + 7 + 8) && destroyed == 4,
	 "std::thread, thread_local destructors");

  std::ostringstream os;
  os << 3.25 << ' ' << std::hex << 255;
  check (os.str () == "3.25 ff", "ostringstream: " + os.str ());

  std::map<std::string, std::unique_ptr<int>> map;
  map["b"] = std::make_unique<int> (2);
  map["a"] = std::make_unique<int> (1);
  check (map.begin ()->first == "a" && *map["b"] == 2, "std::map");

  if (failures == 0)
    std::cout << "GLIBC PASS" << std::endl;
  else
    std::cout << "GLIBC FAIL: " << failures << std::endl;
  return failures != 0;
}
