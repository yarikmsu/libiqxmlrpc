//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#include <stdexcept>
#include "except.h"
#include "xml_builder.h"

namespace iqxmlrpc {

namespace {

[[noreturn]] void
throwBuildError()
{
  // The message can be null, for instance when libxml2 ran out of memory.
  const xmlError* err = xmlGetLastError();
  throw XmlBuild_error(err && err->message ? err->message : "unknown error");
}

// The xmlTextWriter functions return a negative value on error, and it is not
// always -1: in libxml2 2.15, xmlTextWriterFlush returns -2 when the output
// buffer can't grow.
void
checkResult(int res)
{
  if (res < 0)
    throwBuildError();
}

// xmlBufferLength() returns int, but the length it reports is an unsigned int
// (xmlBuffer::use). Older libxml2, such as 2.9, lets a buffer grow past
// INT_MAX, so the int comes back negative. Converting it back to unsigned int
// gives the real length; converting it straight to size_t would not.
size_t
bufferLength(const xmlBuffer* buf)
{
  return static_cast<unsigned int>(xmlBufferLength(buf));
}

} // anonymous namespace

//
// XmlBuilder::Node
//

XmlBuilder::Node::Node(XmlBuilder& w, const char* name):
  ctx(w)
{
  auto xname = reinterpret_cast<const xmlChar*>(name);
  checkResult(xmlTextWriterStartElement(ctx.writer, xname));
}

XmlBuilder::Node::~Node()
{
  xmlTextWriterEndElement(ctx.writer);
}

void
XmlBuilder::Node::set_textdata(const std::string& data)
{
  ctx.add_textdata(data);
}

//
// XmlBuilder
//

XmlBuilder::XmlBuilder():
  buf(xmlBufferCreate()),
  writer(nullptr)
{
  writer = xmlNewTextWriterMemory(buf, 0);
  if (!writer)
    throwBuildError();
  checkResult(xmlTextWriterStartDocument(writer, nullptr, "UTF-8", nullptr));
}

XmlBuilder::~XmlBuilder()
{
  xmlFreeTextWriter(writer);
  xmlBufferFree(buf);
}

void
XmlBuilder::add_textdata(const std::string& data)
{
  auto xdata = reinterpret_cast<const xmlChar*>(data.c_str());
  checkResult(xmlTextWriterWriteString(writer, xdata));
}

void
XmlBuilder::stop()
{
  checkResult(xmlTextWriterEndDocument(writer));
}

// content() and content_view() check the flush themselves because stop() can
// miss a failed one: libxml2 2.9's xmlTextWriterEndDocument adds the flush's
// -1 to its byte count instead of returning an error. Once a flush has failed,
// every later one fails too, so the check here still catches it.
std::string
XmlBuilder::content() const
{
  checkResult(xmlTextWriterFlush(writer));
  auto cdata = reinterpret_cast<const char*>(xmlBufferContent(buf));
  return std::string(cdata, bufferLength(buf));
}

std::string_view
XmlBuilder::content_view() const
{
  checkResult(xmlTextWriterFlush(writer));
  auto cdata = reinterpret_cast<const char*>(xmlBufferContent(buf));
  return std::string_view(cdata, bufferLength(buf));
}

} // namespace iqxmlrpc
// vim:ts=2:sw=2:et
