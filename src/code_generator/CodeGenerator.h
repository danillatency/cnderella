#ifndef codegeneratorheader
#define codegeneratorheader

#include <map>
#include <set>
#include <string>
#include <vector>

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Value.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/GlobalVariable.h>

#include "../semantical_analyzer/AASTreeVertices.h"

using namespace llvm;
using namespace std;

class CodeGenerator {
public:
	aast::Program* tree;
	LLVMContext context;
	IRBuilder<> builder;
	Module module;
	FunctionCallee mallocFunction;
	FunctionCallee printfFunction;
	FunctionCallee scanfFunction;
	FunctionCallee memsetFunction;
	map<string, StructType*> structures;
	map<string, Function*> functions;
	map<string, aast::ClassStatement*> functionDeclarations;
	map<aast::Entity*, AllocaInst*> stackSpaces;
	map<string, GlobalVariable*> vtables;
	map<string, vector<aast::Declaration*>> classFields;
	map<string, vector<aast::MethodDeclaration*>> classMethods;
	map<string, map<string, unsigned int>> vtableSlots;
	set<string> collectedFunctions;
	Function* currentFunction;

	CodeGenerator(aast::Program* tree);

	string produceMethodUniqueName(string className, string methodName, vector<aast::ParameterDeclaration*>* parameterDeclarations);

	aast::ClassStatement* byUniqueName(string name);

	void collectStructures();

	void collectFunction(aast::ClassStatement* classStatement, string inClass);

	void generate();

	// Creates lang_start_<class-index>(argc, argv) for every AAST class.
	void generateStartFunctions();

	// Writes the LLVM module and the C++ class-name dispatcher.
	void writeIR(string filename);
	void writeLauncher(string filename);

	void generateFunction(aast::ClassStatement* methodOrConstructorDeclaration);

	void generateAnyBody(aast::AnyBody* body);

	void generateLocalDeclaration(aast::LocalDeclaration* localDeclaration);

	Value* generateExpression(aast::Expression* expression);

	void generateAssignment(aast::Assignment* assignment);

	AllocaInst* allocateStackSpace(Function* f, Value* initializer, string name);

private:
	struct ThisOverride {
		Value* value;
		aast::ClassDeclaration* type;
	};

	struct LValue {
		Value* address;
		Type* type;
	};

	vector<ThisOverride> thisOverrides;
	int dynamicTypeInitializationDepth = 0;
	aast::ClassDeclaration* currentClass = nullptr;

	string signatureKey(string methodName, vector<string> parameterTypes);
	vector<string> getParameterTypes(vector<aast::ParameterDeclaration*>* parameters);
	vector<string> getExpressionTypes(vector<aast::Expression*> expressions);

	aast::ClassDeclaration* getClass(string name);
	aast::ClassDeclaration* getBaseClass(aast::ClassDeclaration* classDeclaration);
	aast::MethodDeclaration* getMethod(aast::ClassDeclaration* classDeclaration, string name, vector<string> parameterTypes);
	aast::ConstructorDeclaration* getConstructor(aast::ClassDeclaration* classDeclaration, vector<string> parameterTypes);

	vector<aast::Declaration*> getFields(aast::ClassDeclaration* classDeclaration);
	vector<aast::MethodDeclaration*> getMethods(aast::ClassDeclaration* classDeclaration);
	int getFieldIndex(aast::ClassDeclaration* classDeclaration, aast::Declaration* declaration);
	Type* getFieldType(aast::Declaration* declaration);
	Type* getSystemReturnType(string name, unsigned int argumentCount);

	void collectVirtualTables();
	Value* createObject(aast::ClassDeclaration* classDeclaration, vector<Value*> arguments, vector<string> argumentTypes);
	Value* callMethod(Value* object, aast::ClassDeclaration* staticType, aast::MethodDeclaration* method, vector<Value*> arguments, bool virtualCall);
	Value* callConstructor(Value* object, aast::ClassDeclaration* classDeclaration, vector<Value*> arguments, vector<string> argumentTypes);

	Value* generateSystemCall(string name, vector<Value*> arguments, bool asAddress = false);
	Value* generateDynamicPrint(Value* object);
	Value* generateLiteral(aast::LiteralBeginningExpression* expression);
	Value* generateExpressionPrefix(aast::Expression* expression, unsigned int count);
	LValue generateLValue(aast::Expression* expression);
	Value* generateInitialValue(aast::Declaration* declaration);

	Value* getThisValue(aast::EnclosingEntity* enclosing);
	aast::ClassDeclaration* getThisType(aast::EnclosingEntity* enclosing);
	Value* getFieldAddress(Value* object, aast::ClassDeclaration* classDeclaration, aast::Declaration* declaration);
	Value* loadEntity(aast::Entity* entity, aast::Expression* expression);
	Value* convertValue(Value* value, Type* type, bool signedInteger = true);
	Value* generateCondition(aast::Expression* expression);

	void generateIf(aast::IfStatement* statement);
	void generateWhile(aast::WhileStatement* statement);
	void generateReturn(aast::ReturnStatement* statement);
	void generateExpressionStatement(aast::Expression* expression);

	void initializeObjectFields(Value* object, aast::ClassDeclaration* classDeclaration);
	void setObjectVTable(Value* object, aast::ClassDeclaration* classDeclaration);
	FunctionType* getMethodFunctionType(aast::MethodDeclaration* method);
	FunctionType* getConstructorFunctionType(aast::ConstructorDeclaration* constructor);
};

#endif
