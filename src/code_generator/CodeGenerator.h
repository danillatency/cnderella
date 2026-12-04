#ifndef codegeneratorheader
#define codegeneratorheader

#include <map>
#include <set>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Value.h>
#include <llvm/IR/Instructions.h>

#include "../semantical_analyzer/AASTreeVertices.h"


using namespace llvm;


class CodeGenerator {
public:
	aast::Program* tree;
	LLVMContext context;  // owns LLVM data structures, required by some APIs
	IRBuilder<> builder;  // builds IR
	Module module;  // contains all memory, functions and global variables
	FunctionCallee mallocFunction;
	std::map<string, StructType*> structures;
	std::map<string, Function*> functions;
	std::map<aast::Entity*, AllocaInst*> stackSpaces;
	std::set<string> collectedFunctions;
	Function* currentFunction;

	CodeGenerator(aast::Program* tree);

	string produceMethodUniqueName(string className, string methodName, vector<aast::ParameterDeclaration*>* parameterDeclarations);

	aast::ClassStatement* byUniqueName(string name);

	void collectStructures();

	void collectFunction(aast::ClassStatement*, string inClass);

	void generate();

	void generateFunction(aast::ClassStatement* methodOrConstructorDeclaration);

	void generateAnyBody(aast::AnyBody* body);

	void generateLocalDeclaration(aast::LocalDeclaration* localDeclaration);

	Value* generateExpression(aast::Expression* expression);

	void generateAssignment(aast::Assignment* assignment);

	AllocaInst* allocateStackSpace(Function* f, Value* initializer, string name);
};


#endif
