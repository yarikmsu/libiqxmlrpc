//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#ifndef IQXMLRPC_PARSER2_H
#define IQXMLRPC_PARSER2_H

#include <memory>
#include <string>
#include <vector>
#include "parse_depth.h"

namespace iqxmlrpc {

class Parser;

class BuilderBase {
public:
  //! Default maximum XML nesting depth; see parse_depth.h.
  static constexpr int MAX_PARSE_DEPTH = DEFAULT_MAX_PARSE_DEPTH;

  //! Maximum allowed XML element count (DoS protection).
  //! Prevents "wide" XML attacks with excessive elements.
  //! 10 million supports large batch operations (e.g., 25K lines × 30 params × 4 elements).
  static constexpr int MAX_ELEMENT_COUNT = 10000000;

  BuilderBase(Parser&, bool expect_text = false);
  virtual ~BuilderBase() = default;

  void
  visit_element(const std::string& tag);

  void
  visit_element_end(const std::string& tag);

  void
  visit_text(const std::string&);

  //! Move version for efficiency when text data is a temporary.
  void
  visit_text(std::string&&);

  bool
  expects_text() const
  {
    return expect_text_;
  }

  int
  depth() const
  {
    return depth_;
  }

  bool
  wants_exit() const
  {
    return want_exit_;
  }

  void
  build(bool flat = false);

protected:
  template <class R, class BUILDER>
  R
  sub_build(bool flat = false)
  {
    BUILDER b(parser_);
    b.build(flat);
    return b.result();
  }

  void
  want_exit()
  {
    want_exit_ = true;
  }

  virtual void
  do_visit_element(const std::string&) = 0;

  virtual void
  do_visit_element_end(const std::string&);

  virtual void
  do_visit_text(const std::string&);

  //! Move version for efficient text handling. Default forwards to const-ref version.
  virtual void
  do_visit_text(std::string&&);

  Parser& parser_;
  int depth_;
  bool expect_text_;
  bool want_exit_;
};

class Parser {
public:
  //! libxml2 may read buf in place, without a copy, so buf must stay alive
  //! and unchanged until the Parser is destroyed. A temporary string would
  //! die first, so the constructor for temporaries is deleted (const&&
  //! takes both const and non-const temporaries).
  //! \param max_depth Maximum XML nesting depth; the root element is at
  //! depth 0. Deeper input throws Parse_depth_error. Must pass
  //! check_max_parse_depth().
  explicit Parser(const std::string& buf,
                  int max_depth = DEFAULT_MAX_PARSE_DEPTH);
  explicit Parser(const std::string&&, int = DEFAULT_MAX_PARSE_DEPTH) = delete;

  //! A copy would share the reader and could outlive buf unnoticed.
  Parser(const Parser&) = delete;
  Parser& operator=(const Parser&) = delete;

  void
  parse(BuilderBase& builder);

  std::string
  get_data();

  std::string
  context() const;

  //! Returns the current XML nesting depth from libxml2.
  int
  xml_depth() const;

  //! Returns the total element count seen so far.
  int
  element_count() const;

  //! Increments and returns the element count.
  int
  increment_element_count();

  int
  max_depth() const { return max_depth_; }

private:
  class Impl;
  std::shared_ptr<Impl> impl_;
  int max_depth_;
};

class StateMachine {
public:
  struct StateTransition {
    int prev_state;
    int new_state;
    const char* tag;
  };

  StateMachine(const Parser&, int start_state);

  void
  set_transitions(const StateTransition*);

  int
  get_state() const { return curr_; }

  int
  change(const std::string& tag);

  void
  set_state(int new_state);

private:
  typedef const StateTransition* TransitionMap;

  const Parser& parser_;
  int curr_;
  TransitionMap trans_ = nullptr;
};

} // namespace iqxmlrpc

#endif
// vim:sw=2:ts=2:et:
