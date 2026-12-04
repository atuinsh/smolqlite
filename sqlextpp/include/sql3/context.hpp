#ifndef SQLEXTPP_CONTEXT_HPP
#define SQLEXTPP_CONTEXT_HPP

extern "C" {
struct sqlite3_context;
}

namespace sqlextpp {

struct Context {
 private:
  struct sqlite3_context* inner_;
};

}  // namespace sqlextpp

#endif  // SQLEXTPP_CONTEXT_HPP
