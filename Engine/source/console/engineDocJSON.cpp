//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to
// deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.
//-----------------------------------------------------------------------------

#include "platform/platform.h"
#include "console/console.h"

#include "console/engineAPI.h"
#include "console/consoleInternal.h"
#include "console/consoleObject.h"
#include "console/engineTypeInfo.h"
#include "core/stream/fileStream.h"
#include "core/strings/stringFunctions.h"
#include "core/util/str.h"
#include "app/version.h"

#include "console/torquescript/parser.h"
#include "console/torquescript/compiler.h"
#include "console/torquescript/codeBlock.h"

#include <algorithm>
#include <ctime>

/// @file
/// JSON exporter for the TorqueScript API.
///
/// exportScriptAPI() writes every engine class, field, method, callback,
/// global function, console variable and enum as one JSON file.  The format
/// is described in Tools/docgen/schema.md; Tools/docgen/build-docs.js turns
/// it into the reference site.
///
/// The traversal follows engineDoc.cpp (dumpEngineDocs).  Doc strings are
/// written out raw; the generator parses the Doxygen-style markup.
///
/// Every @tsexample block found in a doc string is also listed on its own,
/// and its code is run through the TorqueScript parser (parse only, never
/// compiled or executed) to report whether it is valid syntax.


//-----------------------------------------------------------------------------
// JSON writing.
//-----------------------------------------------------------------------------

static void writeRaw( Stream& stream, const char* text )
{
   stream.writeText( text );
}

static void writeInt( Stream& stream, S32 value )
{
   char buffer[ 32 ];
   dSprintf( buffer, sizeof( buffer ), "%d", value );
   stream.writeText( buffer );
}

static void writeBool( Stream& stream, bool value )
{
   stream.writeText( value ? "true" : "false" );
}

/// Return the length of the valid UTF-8 sequence starting at @a p, or 0
/// if the bytes there are not valid UTF-8.
static U32 utf8SequenceLength( const U8* p )
{
   U32 length;
   if( p[ 0 ] >= 0xC2 && p[ 0 ] <= 0xDF )
      length = 2;
   else if( p[ 0 ] >= 0xE0 && p[ 0 ] <= 0xEF )
      length = 3;
   else if( p[ 0 ] >= 0xF0 && p[ 0 ] <= 0xF4 )
      length = 4;
   else
      return 0;

   // Continuation bytes are 10xxxxxx.  The terminating NUL fails this
   // check, so we never read past the end of the string.
   for( U32 i = 1; i < length; ++ i )
      if( ( p[ i ] & 0xC0 ) != 0x80 )
         return 0;

   return length;
}

/// Write @a text as a quoted JSON string.  NULL is written as "".
///
/// Quotes, backslashes and control characters are escaped.  Bytes that are
/// not valid UTF-8 are taken to be Latin-1 and written as \\u00XX so that
/// the output is always valid UTF-8.
static void writeString( Stream& stream, const char* text )
{
   StringBuilder out;
   out.append( '"' );

   if( text )
   {
      const U8* p = reinterpret_cast< const U8* >( text );
      while( *p )
      {
         const U8 c = *p;

         if( c == '"' )
            out.append( "\\\"" );
         else if( c == '\\' )
            out.append( "\\\\" );
         else if( c == '\n' )
            out.append( "\\n" );
         else if( c == '\t' )
            out.append( "\\t" );
         else if( c == '\r' )
            out.append( "\\r" );
         else if( c == '\b' )
            out.append( "\\b" );
         else if( c == '\f' )
            out.append( "\\f" );
         else if( c < 0x20 )
            out.format( "\\u%04x", U32( c ) );
         else if( c < 0x80 )
            out.append( char( c ) );
         else
         {
            const U32 length = utf8SequenceLength( p );
            if( length )
            {
               out.append( reinterpret_cast< const char* >( p ), length );
               p += length;
               continue;
            }

            out.format( "\\u%04x", U32( c ) );
         }

         ++ p;
      }
   }

   out.append( '"' );

   const String result = out.end();
   stream.write( result.length(), result.c_str() );
}

static void writeString( Stream& stream, const String& text )
{
   writeString( stream, text.c_str() );
}

/// Write `"key": ` ready for a value.
static void writeKey( Stream& stream, const char* key )
{
   writeString( stream, key );
   writeRaw( stream, ": " );
}


//-----------------------------------------------------------------------------
// Sorting helpers.
//-----------------------------------------------------------------------------

/// Case-insensitive name order.  Names that differ only in case fall back to
/// a case-sensitive compare so the output order is always the same.
static bool nameLess( const char* a, const char* b )
{
   if( !a )
      a = "";
   if( !b )
      b = "";

   const S32 result = dStricmp( a, b );
   if( result != 0 )
      return result < 0;

   return dStrcmp( a, b ) < 0;
}

/// The script-visible name of a namespace entry.  Callbacks are stored under
/// a mangled name ("onAdd_12_cb"); the real name is in cb.mCallbackName.
static const char* entryName( const Namespace::Entry* entry )
{
   if( entry->mType == Namespace::Entry::ScriptCallbackType )
      return entry->cb.mCallbackName;

   return entry->mFunctionName;
}

static bool entryLess( const Namespace::Entry* a, const Namespace::Entry* b )
{
   return nameLess( entryName( a ), entryName( b ) );
}


//-----------------------------------------------------------------------------
// @tsexample collection and syntax checking.
//-----------------------------------------------------------------------------

struct ScriptExample
{
   String owner;
   S32 index;
   String code;
};

static Vector< ScriptExample > smExamples;

/// Find every @tsexample ... @endtsexample block in @a doc and remember it
/// under @a owner.
static void collectExamples( const String& owner, const char* doc )
{
   if( !doc || !doc[ 0 ] )
      return;

   static const char* sBeginTag = "@tsexample";
   static const char* sEndTag = "@endtsexample";

   S32 index = 0;
   const char* walk = doc;

   while( ( walk = dStrstr( walk, sBeginTag ) ) != NULL )
   {
      const char* start = walk + dStrlen( sBeginTag );

      // Skip the rest of the tag word, e.g. "@tsexample_nopar".
      while( *start && ( dIsalnum( *start ) || *start == '_' ) )
         start ++;

      // An example with no end tag runs to the end of the doc string.
      const char* end = dStrstr( start, sEndTag );
      const char* stop = end ? end : start + dStrlen( start );

      ScriptExample example;
      example.owner = owner;
      example.index = index ++;
      example.code = String( start, stop - start ).trim();
      smExamples.push_back( example );

      walk = end ? end + dStrlen( sEndTag ) : stop;
   }
}

/// File name handed to the scanner while checking an example.  It shows up
/// in the parser's error lines, which is how captureParseError() picks them
/// out from other console output.
static const char* smExampleFileName = "@tsexample";

/// Syntax errors reported while parsing the current example.
static String smParseErrors;

/// Console consumer installed only while an example is being parsed.
/// CMDerror() reports syntax errors through Con::errorf() as
/// "<file> Line: <n> - <message>"; keep the part from "Line:" on.
static void captureParseError( U32 level, const char* consoleLine )
{
   String marker = String::ToString( "%s Line:", smExampleFileName );
   const char* found = dStrstr( consoleLine, marker.c_str() );
   if( !found )
      return;

   if( !smParseErrors.isEmpty() )
      smParseErrors += "\n";
   smParseErrors += found + dStrlen( smExampleFileName ) + 1;
}

/// Parse @a code with the TorqueScript parser without compiling or running
/// it.  Returns true if the code is valid syntax; otherwise sets @a outError
/// to the parser's message.
///
/// This is the first half of CodeBlock::compile(): reset the parser state,
/// scan and parse, check Compiler::gSyntaxError.  It stops before the
/// syntax tree is compiled, so no code is generated, nothing is written to
/// disk and nothing is executed.  The syntax tree lives in the compiler's
/// scratch allocator and is freed straight away.
static bool checkExampleSyntax( const String& code, String& outError )
{
   smParseErrors = String();

   // Reset the parser state the same way CodeBlock::compile() does.
   Compiler::gSyntaxError = false;
   Compiler::consoleAllocReset();
   Script::gStatementList = NULL;

   // One grammar action reads the line number through
   // CodeBlock::smCurrentParser, so point it at our parser for the
   // duration of the parse.
   TorqueScriptParser parser;
   TorqueScriptParser* prevParser = CodeBlock::smCurrentParser;
   CodeBlock::smCurrentParser = &parser;

   Con::addConsumer( captureParseError );

   parser.setScanBuffer( code.c_str(), smExampleFileName );
   parser.restart( NULL );
   const S32 result = parser.parse();

   Con::removeConsumer( captureParseError );

   CodeBlock::smCurrentParser = prevParser;

   const bool ok = ( result == 0 ) && !Compiler::gSyntaxError;

   // Throw the syntax tree away and leave the parser clean for the next
   // compile.
   Script::gStatementList = NULL;
   Compiler::consoleAllocReset();
   Compiler::gSyntaxError = false;

   if( ok )
      outError = String();
   else if( !smParseErrors.isEmpty() )
      outError = smParseErrors;
   else
      outError = "syntax error";   // The console was inactive, so the message wasn't seen.

   smParseErrors = String();
   return ok;
}


//-----------------------------------------------------------------------------
// Namespace entries (methods, functions, callbacks).
//-----------------------------------------------------------------------------

/// Split the engine's prototype for @a entry into the return type and the
/// argument list, using the same helpers engineDoc.cpp prints with.
///
/// getPrototypeString() is "<returns> <name><args>" where <args> is
/// getArgumentsString(), so the return type is whatever is left once the
/// name and arguments are taken off the end.
static void getPrototypeParts( const Namespace::Entry* entry, String& outReturns, String& outArgs )
{
   const String prototype = entry->getPrototypeString();
   const String args = entry->getArgumentsString();
   const String tail = String( entryName( entry ) ) + args;

   outReturns = String();
   if( prototype.length() >= tail.length() &&
       dStrcmp( prototype.c_str() + prototype.length() - tail.length(), tail.c_str() ) == 0 )
      outReturns = String( prototype.c_str(), prototype.length() - tail.length() ).trim();

   outArgs = args.trim();
   if( outArgs.isEmpty() )
      outArgs = "()";
}

/// Script-visible argument counts for @a entry.
///
/// mMinArgs/mMaxArgs count argv slots as the console passes them: argv[0] is
/// always the function name, and for object methods argv[1] is %this.  So a
/// global function or static method has one hidden slot and an object method
/// has two.  mMaxArgs of 0 means "no limit" and is written as -1.
static void getScriptArgCounts( const Namespace* ns, const Namespace::Entry* entry, S32& outMin, S32& outMax )
{
   const bool isStatic = entry->mHeader && entry->mHeader->mIsStatic;
   const S32 hidden = ( ns->mName == NULL || isStatic ) ? 1 : 2;

   outMin = getMax( entry->mMinArgs - hidden, 0 );

   if( entry->mMaxArgs == 0 )
      outMax = -1;
   else
      outMax = getMax( entry->mMaxArgs - hidden, 0 );
}

/// Gather the engine-defined entries of @a ns, sorted by name.  Script
/// functions and group markers are left out, as in engineDoc.cpp.
static void getEngineEntries( Namespace* ns, bool callbacks, Vector< Namespace::Entry* >& outEntries )
{
   // An active package that defines functions in this namespace swaps entry
   // lists with it (Namespace::activatePackage): the engine's entries then sit
   // in the package's namespace of the same name, chained behind this one as
   // its parent. Walk that chain too, or a game with a package active exports
   // no global functions.
   for( Namespace* n = ns; n; n = n->mParent )
   {
      if( n != ns && n->mName != ns->mName )
         break;

      for( Namespace::Entry* walk = n->mEntryList; walk; walk = walk->mNext )
      {
         const S32 type = walk->mType;

         if( type == Namespace::Entry::ConsoleFunctionType ||
             type == Namespace::Entry::GroupMarker )
            continue;

         if( ( type == Namespace::Entry::ScriptCallbackType ) != callbacks )
            continue;

         outEntries.push_back( walk );
      }
   }

   std::sort( outEntries.begin(), outEntries.end(), entryLess );
}

/// Write one class method.
static void writeMethod( Stream& stream, Namespace* ns, Namespace::Entry* entry, const char* className )
{
   String returns, args;
   getPrototypeParts( entry, returns, args );

   S32 minArgs, maxArgs;
   getScriptArgCounts( ns, entry, minArgs, maxArgs );

   const String doc = entry->getDocString().trim();
   collectExamples( String::ToString( "%s::%s", className, entryName( entry ) ), doc.c_str() );

   writeRaw( stream, "{ " );
   writeKey( stream, "name" );      writeString( stream, entryName( entry ) );
   writeRaw( stream, ", " );
   writeKey( stream, "returns" );   writeString( stream, returns );
   writeRaw( stream, ", " );
   writeKey( stream, "args" );      writeString( stream, args );
   writeRaw( stream, ", " );
   writeKey( stream, "minArgs" );   writeInt( stream, minArgs );
   writeRaw( stream, ", " );
   writeKey( stream, "maxArgs" );   writeInt( stream, maxArgs );
   writeRaw( stream, ", " );
   writeKey( stream, "static" );    writeBool( stream, entry->mHeader && entry->mHeader->mIsStatic );
   writeRaw( stream, ", " );
   writeKey( stream, "doc" );       writeString( stream, doc );
   writeRaw( stream, " }" );
}

/// Write one class callback.
static void writeCallback( Stream& stream, Namespace::Entry* entry, const char* className )
{
   String returns, args;
   getPrototypeParts( entry, returns, args );

   const String doc = entry->getDocString().trim();
   collectExamples( String::ToString( "%s::%s", className, entryName( entry ) ), doc.c_str() );

   writeRaw( stream, "{ " );
   writeKey( stream, "name" );      writeString( stream, entryName( entry ) );
   writeRaw( stream, ", " );
   writeKey( stream, "returns" );   writeString( stream, returns );
   writeRaw( stream, ", " );
   writeKey( stream, "args" );      writeString( stream, args );
   writeRaw( stream, ", " );
   writeKey( stream, "doc" );       writeString( stream, doc );
   writeRaw( stream, " }" );
}


//-----------------------------------------------------------------------------
// Classes.
//-----------------------------------------------------------------------------

static const char* getClassKind( AbstractClassRep* rep )
{
   if( rep->isSubclassOf( "SimDataBlock" ) )
      return "datablock";
   if( rep->isSubclassOf( "NetObject" ) )
      return "netobject";
   if( rep->isSubclassOf( "NetEvent" ) )
      return "event";
   return "object";
}

static bool classNamespaceLess( const Namespace* a, const Namespace* b )
{
   return nameLess( a->mName, b->mName );
}

/// Write the fields @a rep declares itself.  Fields that are already
/// defined in the parent class are skipped, as in engineDoc.cpp.
static void writeFields( Stream& stream, AbstractClassRep* rep, const char* className )
{
   AbstractClassRep* parentRep = rep->getParentClass();
   const AbstractClassRep::FieldList& fieldList = rep->mFieldList;

   const char* group = "";
   bool first = true;

   for( U32 i = 0; i < fieldList.size(); ++ i )
   {
      const AbstractClassRep::Field& field = fieldList[ i ];

      switch( field.type )
      {
      case AbstractClassRep::StartArrayFieldType:
      case AbstractClassRep::EndArrayFieldType:
         continue;

      case AbstractClassRep::StartGroupFieldType:
         group = field.pGroupname ? field.pGroupname : "";
         continue;

      case AbstractClassRep::EndGroupFieldType:
         group = "";
         continue;

      default:
         break;
      }

      if( parentRep && parentRep->findField( field.pFieldname ) )
         continue;

      // Same type naming as engineDoc.cpp's dumpClassMember().
      const char* type;
      if( field.type == AbstractClassRep::DeprecatedFieldType )
         type = "deprecated";
      else
      {
         ConsoleBaseType* cbt = ConsoleBaseType::getType( field.type );
         type = cbt ? cbt->getTypeClassName() : "";
      }

      // addProtectedField() is the only way to register a field with its
      // own set or get function; addField() always uses the defaults.
      const bool isProtected = ( field.setDataFn != &defaultProtectedSetFn ) ||
                               ( field.getDataFn != &defaultProtectedGetFn );

      collectExamples( String::ToString( "%s::%s", className, field.pFieldname ), field.pFieldDocs );

      writeRaw( stream, first ? "\n        " : ",\n        " );
      first = false;

      writeRaw( stream, "{ " );
      writeKey( stream, "name" );      writeString( stream, field.pFieldname );
      writeRaw( stream, ", " );
      writeKey( stream, "type" );      writeString( stream, type );
      writeRaw( stream, ", " );
      writeKey( stream, "group" );     writeString( stream, group );
      writeRaw( stream, ", " );
      writeKey( stream, "count" );     writeInt( stream, getMax( field.elementCount, S32( 1 ) ) );
      writeRaw( stream, ", " );
      writeKey( stream, "doc" );       writeString( stream, field.pFieldDocs );
      writeRaw( stream, ", " );
      writeKey( stream, "protected" ); writeBool( stream, isProtected );
      writeRaw( stream, " }" );
   }

   writeRaw( stream, first ? "]" : "\n      ]" );
}

static void writeClass( Stream& stream, Namespace* ns )
{
   AbstractClassRep* rep = ns->mClassRep;
   const char* className = ns->mName;
   AbstractClassRep* parentRep = rep->getParentClass();

   collectExamples( className, ns->mUsage );

   writeRaw( stream, "    {\n" );

   writeRaw( stream, "      " );
   writeKey( stream, "name" );    writeString( stream, className );
   writeRaw( stream, ",\n      " );
   writeKey( stream, "parent" );  writeString( stream, parentRep ? parentRep->getClassName() : "" );
   writeRaw( stream, ",\n      " );
   writeKey( stream, "doc" );     writeString( stream, ns->mUsage );
   writeRaw( stream, ",\n      " );
   writeKey( stream, "kind" );    writeString( stream, getClassKind( rep ) );

   // Fields.
   writeRaw( stream, ",\n      " );
   writeKey( stream, "fields" );
   writeRaw( stream, "[" );
   writeFields( stream, rep, className );

   // Methods.
   Vector< Namespace::Entry* > methods;
   getEngineEntries( ns, false, methods );

   writeRaw( stream, ",\n      " );
   writeKey( stream, "methods" );
   writeRaw( stream, "[" );
   for( U32 i = 0; i < methods.size(); ++ i )
   {
      writeRaw( stream, i == 0 ? "\n        " : ",\n        " );
      writeMethod( stream, ns, methods[ i ], className );
   }
   writeRaw( stream, methods.empty() ? "]" : "\n      ]" );

   // Callbacks.
   Vector< Namespace::Entry* > callbacks;
   getEngineEntries( ns, true, callbacks );

   writeRaw( stream, ",\n      " );
   writeKey( stream, "callbacks" );
   writeRaw( stream, "[" );
   for( U32 i = 0; i < callbacks.size(); ++ i )
   {
      writeRaw( stream, i == 0 ? "\n        " : ",\n        " );
      writeCallback( stream, callbacks[ i ], className );
   }
   writeRaw( stream, callbacks.empty() ? "]" : "\n      ]" );

   writeRaw( stream, "\n    }" );
}

/// Gather the namespaces of engine classes.  Like engineDoc.cpp, only
/// namespaces that come from no package are looked at; engine code never
/// registers into a package.
static void getClassNamespaces( Vector< Namespace* >& outClasses )
{
   for( Namespace* walk = Namespace::mNamespaceList; walk; walk = walk->mNext )
   {
      if( walk->mPackage != NULL || walk->mName == NULL )
         continue;

      if( walk->isClass() )
         outClasses.push_back( walk );
   }

   std::sort( outClasses.begin(), outClasses.end(), classNamespaceLess );
}

static void writeClasses( Stream& stream )
{
   Vector< Namespace* > classes;
   getClassNamespaces( classes );

   writeKey( stream, "classes" );
   writeRaw( stream, "[" );

   for( U32 i = 0; i < classes.size(); ++ i )
   {
      writeRaw( stream, i == 0 ? "\n" : ",\n" );
      writeClass( stream, classes[ i ] );
   }

   writeRaw( stream, classes.empty() ? "]" : "\n  ]" );
}


//-----------------------------------------------------------------------------
// Functions.
//-----------------------------------------------------------------------------

struct FunctionItem
{
   Namespace* ns;
   Namespace::Entry* entry;
};

static bool functionLess( const FunctionItem& a, const FunctionItem& b )
{
   const char* nameA = entryName( a.entry );
   const char* nameB = entryName( b.entry );

   if( dStrcmp( nameA, nameB ) != 0 )
      return nameLess( nameA, nameB );

   // Same name in different namespaces; order by namespace.
   return nameLess( a.ns->mName, b.ns->mName );
}

/// Gather engine functions from the global namespace and from every named
/// namespace that is not an engine class (e.g. static-method holders with
/// no class behind them).  Callbacks outside classes are not part of the
/// schema and are left out.
static void getFunctions( Vector< FunctionItem >& outFunctions )
{
   for( Namespace* walk = Namespace::mNamespaceList; walk; walk = walk->mNext )
   {
      if( walk->mPackage != NULL || walk->mClassRep != NULL )
         continue;

      Vector< Namespace::Entry* > entries;
      getEngineEntries( walk, false, entries );

      for( U32 i = 0; i < entries.size(); ++ i )
      {
         FunctionItem item;
         item.ns = walk;
         item.entry = entries[ i ];
         outFunctions.push_back( item );
      }
   }

   std::sort( outFunctions.begin(), outFunctions.end(), functionLess );
}

static void writeFunctions( Stream& stream )
{
   Vector< FunctionItem > functions;
   getFunctions( functions );

   writeKey( stream, "functions" );
   writeRaw( stream, "[" );

   for( U32 i = 0; i < functions.size(); ++ i )
   {
      Namespace* ns = functions[ i ].ns;
      Namespace::Entry* entry = functions[ i ].entry;

      String returns, args;
      getPrototypeParts( entry, returns, args );

      S32 minArgs, maxArgs;
      getScriptArgCounts( ns, entry, minArgs, maxArgs );

      const char* nsName = ns->mName ? ns->mName : "";
      const String doc = entry->getDocString().trim();

      if( nsName[ 0 ] )
         collectExamples( String::ToString( "%s::%s", nsName, entryName( entry ) ), doc.c_str() );
      else
         collectExamples( entryName( entry ), doc.c_str() );

      writeRaw( stream, i == 0 ? "\n    " : ",\n    " );
      writeRaw( stream, "{ " );
      writeKey( stream, "name" );      writeString( stream, entryName( entry ) );
      writeRaw( stream, ", " );
      writeKey( stream, "namespace" ); writeString( stream, nsName );
      writeRaw( stream, ", " );
      writeKey( stream, "returns" );   writeString( stream, returns );
      writeRaw( stream, ", " );
      writeKey( stream, "args" );      writeString( stream, args );
      writeRaw( stream, ", " );
      writeKey( stream, "minArgs" );   writeInt( stream, minArgs );
      writeRaw( stream, ", " );
      writeKey( stream, "maxArgs" );   writeInt( stream, maxArgs );
      writeRaw( stream, ", " );
      writeKey( stream, "doc" );       writeString( stream, doc );
      writeRaw( stream, " }" );
   }

   writeRaw( stream, functions.empty() ? "]" : "\n  ]" );
}


//-----------------------------------------------------------------------------
// Console variables.
//-----------------------------------------------------------------------------

static bool variableLess( const Dictionary::Entry* a, const Dictionary::Entry* b )
{
   return nameLess( a->name, b->name );
}

/// Gather the variables the engine binds with Con::addVariable.  Those have
/// a console type (type ID >= 0); variables created by script hold a plain
/// int, float or string value (negative type) and are skipped.  Class-scoped
/// statics ("$Class::var") are included too; the schema has no separate
/// place for them.
static void getVariables( Vector< Dictionary::Entry* >& outVariables )
{
   const U32 hashTableSize = Con::gGlobalVars.hashTable->size;
   for( U32 i = 0; i < hashTableSize; ++ i )
      for( Dictionary::Entry* entry = Con::gGlobalVars.hashTable->data[ i ]; entry != NULL; entry = entry->nextEntry )
      {
         if( entry->value.type < 0 )
            continue;

         if( !ConsoleBaseType::getType( entry->value.type ) )
            continue;

         outVariables.push_back( entry );
      }

   std::sort( outVariables.begin(), outVariables.end(), variableLess );
}

static void writeVariables( Stream& stream )
{
   Vector< Dictionary::Entry* > variables;
   getVariables( variables );

   writeKey( stream, "variables" );
   writeRaw( stream, "[" );

   for( U32 i = 0; i < variables.size(); ++ i )
   {
      Dictionary::Entry* entry = variables[ i ];
      ConsoleBaseType* type = ConsoleBaseType::getType( entry->value.type );

      collectExamples( entry->name, entry->mUsage );

      writeRaw( stream, i == 0 ? "\n    " : ",\n    " );
      writeRaw( stream, "{ " );
      writeKey( stream, "name" );   writeString( stream, entry->name );
      writeRaw( stream, ", " );
      writeKey( stream, "type" );   writeString( stream, type->getTypeClassName() );
      writeRaw( stream, ", " );
      writeKey( stream, "doc" );    writeString( stream, entry->mUsage );
      writeRaw( stream, " }" );
   }

   writeRaw( stream, variables.empty() ? "]" : "\n  ]" );
}


//-----------------------------------------------------------------------------
// Enums and bitfields.
//-----------------------------------------------------------------------------

static bool enumLess( const EngineTypeInfo* a, const EngineTypeInfo* b )
{
   return nameLess( a->getTypeName(), b->getTypeName() );
}

static void writeEnums( Stream& stream )
{
   Vector< const EngineTypeInfo* > enums;
   for( const EngineTypeInfo* type = EngineTypeInfo::getFirstType();
        type != NULL; type = type->getNextType() )
      if( ( type->isEnum() || type->isBitfield() ) && type->getEnumTable() )
         enums.push_back( type );

   std::sort( enums.begin(), enums.end(), enumLess );

   writeKey( stream, "enums" );
   writeRaw( stream, "[" );

   for( U32 i = 0; i < enums.size(); ++ i )
   {
      const EngineTypeInfo* type = enums[ i ];
      const char* typeName = type->getTypeName();

      collectExamples( typeName, type->getDocString() );

      writeRaw( stream, i == 0 ? "\n    {\n      " : ",\n    {\n      " );
      writeKey( stream, "name" );      writeString( stream, typeName );
      writeRaw( stream, ",\n      " );
      writeKey( stream, "doc" );       writeString( stream, type->getDocString() );
      writeRaw( stream, ",\n      " );
      writeKey( stream, "bitfield" );  writeBool( stream, type->isBitfield() );
      writeRaw( stream, ",\n      " );
      writeKey( stream, "values" );
      writeRaw( stream, "[" );

      // Values stay in table order, which is the order they were declared.
      const EngineEnumTable& table = *( type->getEnumTable() );
      const U32 numValues = table.getNumValues();
      for( U32 j = 0; j < numValues; ++ j )
      {
         const EngineEnumTable::Value& value = table[ j ];

         collectExamples( String::ToString( "%s::%s", typeName, value.getName() ), value.getDocString() );

         writeRaw( stream, j == 0 ? "\n        " : ",\n        " );
         writeRaw( stream, "{ " );
         writeKey( stream, "name" );   writeString( stream, value.getName() );
         writeRaw( stream, ", " );
         writeKey( stream, "value" );  writeInt( stream, value.getInt() );
         writeRaw( stream, ", " );
         writeKey( stream, "doc" );    writeString( stream, value.getDocString() );
         writeRaw( stream, " }" );
      }

      writeRaw( stream, numValues == 0 ? "]" : "\n      ]" );
      writeRaw( stream, "\n    }" );
   }

   writeRaw( stream, enums.empty() ? "]" : "\n  ]" );
}


//-----------------------------------------------------------------------------
// Examples.
//-----------------------------------------------------------------------------

static void writeExamples( Stream& stream )
{
   // A syntax error in an example makes the parser record it in
   // $ScriptError and bump $ScriptErrorHash.  Put both back afterwards so
   // the export leaves no trace in script state.
   const String savedScriptError = Con::getVariable( "$ScriptError" );
   const String savedScriptErrorHash = Con::getVariable( "$ScriptErrorHash" );

   writeKey( stream, "examples" );
   writeRaw( stream, "[" );

   U32 numFailed = 0;
   for( U32 i = 0; i < smExamples.size(); ++ i )
   {
      const ScriptExample& example = smExamples[ i ];

      String error;
      const bool syntaxOk = checkExampleSyntax( example.code, error );
      if( !syntaxOk )
         numFailed ++;

      writeRaw( stream, i == 0 ? "\n    " : ",\n    " );
      writeRaw( stream, "{ " );
      writeKey( stream, "owner" );     writeString( stream, example.owner );
      writeRaw( stream, ", " );
      writeKey( stream, "index" );     writeInt( stream, example.index );
      writeRaw( stream, ", " );
      writeKey( stream, "code" );      writeString( stream, example.code );
      writeRaw( stream, ", " );
      writeKey( stream, "syntaxOk" );  writeBool( stream, syntaxOk );
      writeRaw( stream, ", " );
      writeKey( stream, "error" );     writeString( stream, error );
      writeRaw( stream, " }" );
   }

   writeRaw( stream, smExamples.empty() ? "]" : "\n  ]" );

   Con::setVariable( "$ScriptError", savedScriptError.c_str() );
   Con::setVariable( "$ScriptErrorHash", savedScriptErrorHash.c_str() );

   Con::printf( "exportScriptAPI - %d examples checked, %d with syntax errors.", smExamples.size(), numFailed );
}


//-----------------------------------------------------------------------------
// Entry point.
//-----------------------------------------------------------------------------

static void writeEngineInfo( Stream& stream )
{
#ifdef TORQUE_APP_NAME
   const char* appName = TORQUE_APP_NAME;
#else
   const char* appName = "Torque3D";
#endif

   // Export time in UTC, ISO 8601.
   char timeBuffer[ 32 ] = "";
   const std::time_t now = std::time( NULL );
   std::tm utc;
#ifdef TORQUE_OS_WIN
   if( gmtime_s( &utc, &now ) == 0 )
#else
   if( gmtime_r( &now, &utc ) != NULL )
#endif
      std::strftime( timeBuffer, sizeof( timeBuffer ), "%Y-%m-%dT%H:%M:%SZ", &utc );

   writeKey( stream, "engine" );
   writeRaw( stream, "{ " );
   writeKey( stream, "version" );     writeString( stream, getVersionString() );
   writeRaw( stream, ", " );
   writeKey( stream, "appName" );     writeString( stream, appName );
   writeRaw( stream, ", " );
   writeKey( stream, "exportedAt" );  writeString( stream, timeBuffer );
   writeRaw( stream, " }" );
}

static bool exportScriptAPI( const char* outputFile )
{
   FileStream stream;
   if( !stream.open( outputFile, Torque::FS::File::Write ) )
   {
      Con::errorf( "exportScriptAPI - Failed to open output file '%s'.", outputFile );
      return false;
   }

   smExamples.clear();

   writeRaw( stream, "{\n  " );
   writeKey( stream, "format" );
   writeInt( stream, 1 );

   writeRaw( stream, ",\n  " );
   writeEngineInfo( stream );

   // Each of these also collects the @tsexample blocks in the doc strings
   // it writes, for writeExamples() at the end.
   writeRaw( stream, ",\n\n  " );
   writeClasses( stream );

   writeRaw( stream, ",\n\n  " );
   writeFunctions( stream );

   writeRaw( stream, ",\n\n  " );
   writeVariables( stream );

   writeRaw( stream, ",\n\n  " );
   writeEnums( stream );

   writeRaw( stream, ",\n\n  " );
   writeExamples( stream );

   writeRaw( stream, "\n}\n" );

   stream.close();
   smExamples.clear();

   return true;
}

DefineEngineFunction( exportScriptAPI, bool, ( const char* outputFile ),,
   "Write the engine's whole TorqueScript API (classes, fields, methods, callbacks, "
   "global functions, console variables and enums) to a JSON file, overwriting any existing content.\n\n"
   "The format is described in Tools/docgen/schema.md.  Doc strings are written raw.  "
   "Every TorqueScript example block in a doc string is also listed and checked with the TorqueScript "
   "parser; the examples are parsed only, never compiled or run.\n"
   "@param outputFile The relative or absolute output file path and name.\n"
   "@return Returns true if successful.\n"
   "@ingroup Console" )
{
   return exportScriptAPI( outputFile );
}
