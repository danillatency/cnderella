#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <fstream>

#include <llvm/Support/FileSystem.h>
#include <llvm/Support/raw_ostream.h>

#include <llvm/IR/Type.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Verifier.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/DerivedTypes.h>

#include "CodeGenerator.h"

using namespace llvm;
using namespace std;


static bool startsWith(string value, string prefix) {
	return value.compare(0, prefix.size(), prefix) == 0;
}


static string escapeCppString(const string& value) {
	string result;
	for (unsigned char character : value) {
		switch (character) {
		case '\\': result += "\\\\"; break;
		case '"': result += "\\\""; break;
		case '\n': result += "\\n"; break;
		case '\r': result += "\\r"; break;
		case '\t': result += "\\t"; break;
		default:
			if (character < 0x20 || character >= 0x7f) {
				result += '\\';
				result += static_cast<char>('0' + ((character >> 6) & 7));
				result += static_cast<char>('0' + ((character >> 3) & 7));
				result += static_cast<char>('0' + (character & 7));
			}
			else result += static_cast<char>(character);
			break;
		}
	}
	return result;
}



CodeGenerator::CodeGenerator(aast::Program* tree)
	: tree(tree), builder(context), module("m", context), currentFunction(nullptr) {
	this->mallocFunction = this->module.getOrInsertFunction(
		"malloc",
		FunctionType::get(this->builder.getPtrTy(), { this->builder.getInt64Ty() }, false)
	);
	this->printfFunction = this->module.getOrInsertFunction(
		"printf",
		FunctionType::get(this->builder.getInt32Ty(), { this->builder.getPtrTy() }, true)
	);
	this->scanfFunction = this->module.getOrInsertFunction(
		"scanf",
		FunctionType::get(this->builder.getInt32Ty(), { this->builder.getPtrTy() }, true)
	);
	this->memsetFunction = this->module.getOrInsertFunction(
		"memset",
		FunctionType::get(this->builder.getPtrTy(), { this->builder.getPtrTy(), this->builder.getInt32Ty(), this->builder.getInt64Ty() }, false)
	);
	this->module.setDataLayout("e-p:64:64-i64:64-n8:16:32:64-S128");
}


string CodeGenerator::signatureKey(string methodName, vector<string> parameterTypes) {
	string result = methodName + "(";
	for (int i = 0; i < parameterTypes.size(); i++) {
		if (i) result += ",";
		result += parameterTypes.at(i);
	}
	return result + ")";
}


vector<string> CodeGenerator::getParameterTypes(vector<aast::ParameterDeclaration*>* parameters) {
	vector<string> result;
	if (!parameters) return result;
	for (int i = 0; i < parameters->size(); i++)
		result.push_back(parameters->at(i)->getType());
	return result;
}


vector<string> CodeGenerator::getExpressionTypes(vector<aast::Expression*> expressions) {
	vector<string> result;
	for (int i = 0; i < expressions.size(); i++) {
		aast::Expression* expression = expressions.at(i);
		string type = expression->getType();

		// The literal mapper expands literals into synthetic object construction.
		// The constructor's class name is more reliable than getType() here.
		aast::LiteralBeginningExpression* literal =
			dynamic_cast<aast::LiteralBeginningExpression*>(expression);
		if (literal) {
			vector<aast::Statement*>* statements = literal->getLiteralCreationStatements();
			if (statements && !statements->empty()) {
				aast::LocalDeclaration* declaration =
					dynamic_cast<aast::LocalDeclaration*>(statements->at(0));
				aast::IdentifierBeginningExpression* classExpression = declaration
					? dynamic_cast<aast::IdentifierBeginningExpression*>(declaration->getExpression())
					: nullptr;
				if (classExpression) type = classExpression->getIdentifier();
			}
		}

		// Array literal expansion builds arguments such as Integer(arraySize).
		// This is a constructor expression, so its result type is the class name
		// at the beginning of the expression, even if the type checker left it empty.
		aast::IdentifierBeginningExpression* identifier =
			dynamic_cast<aast::IdentifierBeginningExpression*>(expression);
		if (identifier && !identifier->getAccessesAndCalls()->empty() &&
			dynamic_cast<aast::Call*>(identifier->getAccessesAndCalls()->at(0)) &&
			this->getClass(identifier->getIdentifier())) {
			type = identifier->getIdentifier();
		}

		// Resolve an untyped reference from its declaration when possible.
		if (type.empty() && identifier && expression->getEnclosing()) {
			aast::Entity* entity = expression->getEnclosing()->searchEverywhere(identifier->getIdentifier(), nullptr);
			if (aast::ParameterDeclaration* parameter = dynamic_cast<aast::ParameterDeclaration*>(entity))
				type = parameter->getType();
			else if (aast::LocalDeclaration* local = dynamic_cast<aast::LocalDeclaration*>(entity))
				type = local->getExpression() ? local->getExpression()->getType() : "";
			else if (aast::Declaration* declaration = dynamic_cast<aast::Declaration*>(entity))
				type = declaration->getExpression() ? declaration->getExpression()->getType() : "";
		}

		if (type.empty()) {
			aast::ThisBeginningExpression* thisExpression =
				dynamic_cast<aast::ThisBeginningExpression*>(expression);
			if (thisExpression && thisExpression->getEnclosing() && thisExpression->getEnclosing()->getThis())
				type = thisExpression->getEnclosing()->getThis()->getClassName();
		}

		if (type.empty()) {
			aast::BaseBeginningExpression* baseExpression =
				dynamic_cast<aast::BaseBeginningExpression*>(expression);
			if (baseExpression && baseExpression->getEnclosing() && baseExpression->getEnclosing()->getThis())
				type = baseExpression->getEnclosing()->getThis()->getClassBaseName();
		}

		result.push_back(type);
	}
	return result;
}

string CodeGenerator::produceMethodUniqueName(string className, string methodName, vector<aast::ParameterDeclaration*>* parameterDeclarations) {
	string result = className + "." + methodName;
	if (!parameterDeclarations) return result;
	for (int i = 0; i < parameterDeclarations->size(); i++)
		result += "." + parameterDeclarations->at(i)->getType();
	return result;
}


aast::ClassStatement* CodeGenerator::byUniqueName(string name) {
	auto found = this->functionDeclarations.find(name);
	return found == this->functionDeclarations.end() ? nullptr : found->second;
}


aast::ClassDeclaration* CodeGenerator::getClass(string name) {
	if (name.empty() || !this->tree) return nullptr;
	aast::Entity* entity = this->tree->searchHere(name, nullptr);
	if (!entity) entity = this->tree->searchEverywhere(name, nullptr);
	return dynamic_cast<aast::ClassDeclaration*>(entity);
}


aast::ClassDeclaration* CodeGenerator::getBaseClass(aast::ClassDeclaration* classDeclaration) {
	if (!classDeclaration || classDeclaration->getClassBaseName().empty()) return nullptr;
	return this->getClass(classDeclaration->getClassBaseName());
}


aast::MethodDeclaration* CodeGenerator::getMethod(aast::ClassDeclaration* classDeclaration, string name, vector<string> parameterTypes) {
	while (classDeclaration) {
		vector<aast::ClassStatement*>* statements = classDeclaration->getClassBody()->getClassStatements();
		for (int i = 0; i < statements->size(); i++) {
			aast::MethodDeclaration* method = dynamic_cast<aast::MethodDeclaration*>(statements->at(i));
			if (!method || method->getName() != name) continue;
			if (this->getParameterTypes(method->getParameterDeclarations()) == parameterTypes)
				return method;
		}
		classDeclaration = this->getBaseClass(classDeclaration);
	}
	return nullptr;
}


aast::ConstructorDeclaration* CodeGenerator::getConstructor(aast::ClassDeclaration* classDeclaration, vector<string> parameterTypes) {
	if (!classDeclaration) return nullptr;
	vector<aast::ClassStatement*>* statements = classDeclaration->getClassBody()->getClassStatements();
	for (int i = 0; i < statements->size(); i++) {
		aast::ConstructorDeclaration* constructor = dynamic_cast<aast::ConstructorDeclaration*>(statements->at(i));
		if (!constructor) continue;
		if (this->getParameterTypes(constructor->getParameterDeclarations()) == parameterTypes)
			return constructor;
	}
	return nullptr;
}


vector<aast::Declaration*> CodeGenerator::getFields(aast::ClassDeclaration* classDeclaration) {
	vector<aast::ClassDeclaration*> hierarchy;
	set<string> visited;
	while (classDeclaration && !visited.count(classDeclaration->getClassName())) {
		visited.insert(classDeclaration->getClassName());
		hierarchy.push_back(classDeclaration);
		classDeclaration = this->getBaseClass(classDeclaration);
	}
	std::reverse(hierarchy.begin(), hierarchy.end());

	vector<aast::Declaration*> result;
	for (int i = 0; i < hierarchy.size(); i++) {
		vector<aast::ClassStatement*>* statements = hierarchy.at(i)->getClassBody()->getClassStatements();
		for (int j = 0; j < statements->size(); j++) {
			aast::Declaration* declaration = dynamic_cast<aast::Declaration*>(statements->at(j));
			if (!declaration) continue;
			auto found = std::find_if(result.begin(), result.end(), [declaration](aast::Declaration* current) {
				return current->getName() == declaration->getName();
			});
			if (found == result.end()) result.push_back(declaration);
			else *found = declaration;
		}
	}
	return result;
}


vector<aast::MethodDeclaration*> CodeGenerator::getMethods(aast::ClassDeclaration* classDeclaration) {
	vector<aast::ClassDeclaration*> hierarchy;
	set<string> visited;
	while (classDeclaration && !visited.count(classDeclaration->getClassName())) {
		visited.insert(classDeclaration->getClassName());
		hierarchy.push_back(classDeclaration);
		classDeclaration = this->getBaseClass(classDeclaration);
	}
	std::reverse(hierarchy.begin(), hierarchy.end());

	vector<aast::MethodDeclaration*> result;
	for (int i = 0; i < hierarchy.size(); i++) {
		vector<aast::ClassStatement*>* statements = hierarchy.at(i)->getClassBody()->getClassStatements();
		for (int j = 0; j < statements->size(); j++) {
			aast::MethodDeclaration* method = dynamic_cast<aast::MethodDeclaration*>(statements->at(j));
			if (!method) continue;
			string key = this->signatureKey(method->getName(), this->getParameterTypes(method->getParameterDeclarations()));
			auto found = std::find_if(result.begin(), result.end(), [this, &key](aast::MethodDeclaration* current) {
				return this->signatureKey(current->getName(), this->getParameterTypes(current->getParameterDeclarations())) == key;
			});
			if (found == result.end()) result.push_back(method);
			else *found = method;
		}
	}
	return result;
}


int CodeGenerator::getFieldIndex(aast::ClassDeclaration* classDeclaration, aast::Declaration* declaration) {
	vector<aast::Declaration*> fields = this->getFields(classDeclaration);
	for (int i = 0; i < fields.size(); i++)
		if (fields.at(i) == declaration || fields.at(i)->getName() == declaration->getName())
			return i + 1; // The first structure member is the vtable pointer.
	return -1;
}


Type* CodeGenerator::getSystemReturnType(string name, unsigned int argumentCount) {
	if (startsWith(name, "systemAllocateInteger_") || name == "systemAllocateInteger" ||
		name == "systemMinimalInteger" || name == "systemMaximalInteger" || name == "systemIntegerInput" ||
		name == "systemFloatToInteger" || name == "systemIntegerPlus" || name == "systemIntegerMultiply" ||
		name == "systemDivide" || name == "systemModulo")
		return this->builder.getInt32Ty();

	if (name == "systemAllocateBoolean" || name == "systemNot" || name == "systemAnd" || name == "systemOr" ||
		name == "systemIntegerLess" || name == "systemIntegerLessEqual" || name == "systemIntegerGreater" ||
		name == "systemIntegerGreaterEqual" || name == "systemIntegerEqual" || name == "systemFloatLess" ||
		name == "systemFloatLessEqual" || name == "systemFloatGreater" || name == "systemFloatGreaterEqual" ||
		name == "systemFloatEqual" || name == "systemCharacterEqual" || startsWith(name, "systemAllocateBoolean_"))
		return this->builder.getInt1Ty();

	if (startsWith(name, "systemAllocateFloat_") || name == "systemAllocateFloat" || name == "systemMinimalFloat" ||
		name == "systemMaximalFloat" || name == "systemIntegerToFloat" || name == "systemFloatPlus" ||
		name == "systemFloatMultiply" || name == "systemFloatDivide")
		return this->builder.getDoubleTy();

	if (startsWith(name, "systemAllocateCharacter_") || name == "systemAllocateCharacter")
		return this->builder.getInt8Ty();

	if (name == "systemAllocateMemory" || name == "systemCast" || name == "systemShiftMemory")
		return this->builder.getPtrTy();

	if (startsWith(name, "systemPrint"))
		return this->builder.getVoidTy();

	return nullptr;
}


Type* CodeGenerator::getFieldType(aast::Declaration* declaration) {
	if (!declaration || !declaration->getExpression()) return this->builder.getPtrTy();
	if (declaration->getExpression()->getType() != "System") return this->builder.getPtrTy();

	aast::IdentifierBeginningExpression* identifier = dynamic_cast<aast::IdentifierBeginningExpression*>(declaration->getExpression());
	if (!identifier) return this->builder.getPtrTy();
	unsigned int argumentCount = 0;
	if (!identifier->getAccessesAndCalls()->empty()) {
		aast::Call* call = dynamic_cast<aast::Call*>(identifier->getAccessesAndCalls()->at(0));
		if (call) argumentCount = call->getExpressions().size();
	}
	Type* type = this->getSystemReturnType(identifier->getIdentifier(), argumentCount);
	return type ? type : this->builder.getPtrTy();
}


FunctionType* CodeGenerator::getMethodFunctionType(aast::MethodDeclaration* method) {
	vector<Type*> parameterTypes(method->getParameterDeclarations()->size() + 1, this->builder.getPtrTy());
	return FunctionType::get(method->getType().empty() ? this->builder.getVoidTy() : this->builder.getPtrTy(), parameterTypes, false);
}


FunctionType* CodeGenerator::getConstructorFunctionType(aast::ConstructorDeclaration* constructor) {
	vector<Type*> parameterTypes(constructor->getParameterDeclarations()->size() + 1, this->builder.getPtrTy());
	return FunctionType::get(this->builder.getVoidTy(), parameterTypes, false);
}


void CodeGenerator::collectStructures() {
	for (int i = 0; i < this->tree->getClassDeclarations()->size(); i++) {
		aast::ClassDeclaration* classDeclaration = this->tree->getClassDeclarations()->at(i);
		string className = classDeclaration->getClassName();
		this->classFields[className] = this->getFields(classDeclaration);
		this->classMethods[className] = this->getMethods(classDeclaration);

		vector<Type*> fieldTypes;
		fieldTypes.push_back(this->builder.getPtrTy()); // vtable
		for (int j = 0; j < this->classFields[className].size(); j++)
			fieldTypes.push_back(this->getFieldType(this->classFields[className].at(j)));

		this->structures[className] = StructType::create(this->context, fieldTypes, className);

		vector<aast::ClassStatement*>* statements = classDeclaration->getClassBody()->getClassStatements();
		for (int j = 0; j < statements->size(); j++)
			this->collectFunction(statements->at(j), className);
	}
}


void CodeGenerator::collectFunction(aast::ClassStatement* classStatement, string inClass) {
	aast::MethodDeclaration* method = dynamic_cast<aast::MethodDeclaration*>(classStatement);
	aast::ConstructorDeclaration* constructor = dynamic_cast<aast::ConstructorDeclaration*>(classStatement);
	if (!method && !constructor) return;

	string uniqueName;
	FunctionType* functionType;
	if (method) {
		uniqueName = this->produceMethodUniqueName(inClass, method->getName(), method->getParameterDeclarations());
		functionType = this->getMethodFunctionType(method);
	}
	else {
		if (constructor->getThis()->getClassName() != inClass) return;
		uniqueName = this->produceMethodUniqueName(inClass, "this", constructor->getParameterDeclarations());
		functionType = this->getConstructorFunctionType(constructor);
	}

	if (this->collectedFunctions.count(uniqueName)) return;
	Function* function = Function::Create(functionType, Function::ExternalLinkage, uniqueName, this->module);
	this->functions[uniqueName] = function;
	this->functionDeclarations[uniqueName] = classStatement;
	this->collectedFunctions.insert(uniqueName);
}


void CodeGenerator::collectVirtualTables() {
	for (int i = 0; i < this->tree->getClassDeclarations()->size(); i++) {
		aast::ClassDeclaration* classDeclaration = this->tree->getClassDeclarations()->at(i);
		string className = classDeclaration->getClassName();
		vector<aast::MethodDeclaration*> methods = this->getMethods(classDeclaration);
		vector<Constant*> entries;

		for (int j = 0; j < methods.size(); j++) {
			aast::MethodDeclaration* method = methods.at(j);
			vector<string> parameterTypes = this->getParameterTypes(method->getParameterDeclarations());
			string key = this->signatureKey(method->getName(), parameterTypes);
			this->vtableSlots[className][key] = j;

			string functionName = this->produceMethodUniqueName(method->getThis()->getClassName(), method->getName(), method->getParameterDeclarations());
			auto function = this->functions.find(functionName);
			if (function == this->functions.end())
				throw runtime_error("Missing method while creating vtable: " + functionName);
			entries.push_back(function->second);
		}

		ArrayType* vtableType = ArrayType::get(this->builder.getPtrTy(), entries.size());
		Constant* initializer = ConstantArray::get(vtableType, entries);
		this->vtables[className] = new GlobalVariable(
			this->module,
			vtableType,
			true,
			GlobalValue::PrivateLinkage,
			initializer,
			className + ".vtable"
		);
	}
}


void CodeGenerator::setObjectVTable(Value* object, aast::ClassDeclaration* classDeclaration) {
	string className = classDeclaration->getClassName();
	Value* address = this->builder.CreateStructGEP(this->structures[className], object, 0, "vtable.address");
	this->builder.CreateStore(this->vtables[className], address);
}


void CodeGenerator::initializeObjectFields(Value* object, aast::ClassDeclaration* classDeclaration) {
	this->thisOverrides.push_back({ object, classDeclaration });
	vector<aast::Declaration*> fields = this->getFields(classDeclaration);
	for (int i = 0; i < fields.size(); i++) {
		aast::Declaration* declaration = fields.at(i);
		if (declaration->getName() == "dynamic_type" && this->dynamicTypeInitializationDepth > 0)
			continue;

		if (declaration->getName() == "dynamic_type") this->dynamicTypeInitializationDepth++;
		Value* initializer = this->generateInitialValue(declaration);
		if (declaration->getName() == "dynamic_type") this->dynamicTypeInitializationDepth--;

		if (!initializer || initializer->getType()->isVoidTy()) continue;
		Type* fieldType = this->getFieldType(declaration);
		initializer = this->convertValue(initializer, fieldType);
		int fieldIndex = this->getFieldIndex(classDeclaration, declaration);
		if (fieldIndex < 1) throw runtime_error("Cannot find field index for " + declaration->getName());
		Value* address = this->builder.CreateStructGEP(this->structures[classDeclaration->getClassName()], object, fieldIndex);
		this->builder.CreateStore(initializer, address);
	}
	this->thisOverrides.pop_back();
}


Value* CodeGenerator::generateInitialValue(aast::Declaration* declaration) {
	if (!declaration->getExpression()) return Constant::getNullValue(this->getFieldType(declaration));
	return this->generateExpression(declaration->getExpression());
}


Value* CodeGenerator::createObject(aast::ClassDeclaration* classDeclaration, vector<Value*> arguments, vector<string> argumentTypes) {
	if (!classDeclaration) throw runtime_error("Cannot construct an unknown class");
	string className = classDeclaration->getClassName();
	Constant* size = ConstantExpr::getSizeOf(this->structures[className]);
	Value* object = this->builder.CreateCall(this->mallocFunction, { size }, "object");
	this->builder.CreateCall(this->memsetFunction, { object, this->builder.getInt32(0), size });
	this->setObjectVTable(object, classDeclaration);
	this->initializeObjectFields(object, classDeclaration);
	this->callConstructor(object, classDeclaration, arguments, argumentTypes);
	return object;
}


Value* CodeGenerator::callConstructor(Value* object, aast::ClassDeclaration* classDeclaration, vector<Value*> arguments, vector<string> argumentTypes) {
	aast::ConstructorDeclaration* constructor = this->getConstructor(classDeclaration, argumentTypes);
	if (!constructor) {
		bool hasConstructors = false;
		vector<aast::ClassStatement*>* statements = classDeclaration->getClassBody()->getClassStatements();
		for (int i = 0; i < statements->size(); i++)
			if (dynamic_cast<aast::ConstructorDeclaration*>(statements->at(i))) hasConstructors = true;
		if (hasConstructors || !arguments.empty()) {
			string received = "";
			for (int i = 0; i < argumentTypes.size(); i++) {
				if (i) received += ", ";
				received += argumentTypes.at(i).empty() ? "<unknown>" : argumentTypes.at(i);
			}
			string available = "";
			for (int i = 0; i < statements->size(); i++) {
				aast::ConstructorDeclaration* candidate =
					dynamic_cast<aast::ConstructorDeclaration*>(statements->at(i));
				if (!candidate) continue;
				if (!available.empty()) available += "; ";
				available += "(";
				vector<string> candidateTypes = this->getParameterTypes(candidate->getParameterDeclarations());
				for (int j = 0; j < candidateTypes.size(); j++) {
					if (j) available += ", ";
					available += candidateTypes.at(j);
				}
				available += ")";
			}
			throw runtime_error("No matching constructor for " + classDeclaration->getClassName() +
				"; received (" + received + "); available: " + (available.empty() ? "<none>" : available));
		}
		return nullptr;
	}

	string uniqueName = this->produceMethodUniqueName(classDeclaration->getClassName(), "this", constructor->getParameterDeclarations());
	Function* function = this->functions.at(uniqueName);
	vector<Value*> callArguments{ object };
	callArguments.insert(callArguments.end(), arguments.begin(), arguments.end());
	return this->builder.CreateCall(function, callArguments);
}


Value* CodeGenerator::callMethod(Value* object, aast::ClassDeclaration* staticType, aast::MethodDeclaration* method, vector<Value*> arguments, bool virtualCall) {
	if (!method) throw runtime_error("Cannot resolve method call");
	string ownerName = method->getThis()->getClassName();
	string functionName = this->produceMethodUniqueName(ownerName, method->getName(), method->getParameterDeclarations());
	Function* function = this->functions.at(functionName);
	vector<Value*> callArguments{ object };
	callArguments.insert(callArguments.end(), arguments.begin(), arguments.end());

	if (!virtualCall || !staticType) return this->builder.CreateCall(function, callArguments);

	string key = this->signatureKey(method->getName(), this->getParameterTypes(method->getParameterDeclarations()));
	auto slot = this->vtableSlots[staticType->getClassName()].find(key);
	if (slot == this->vtableSlots[staticType->getClassName()].end())
		return this->builder.CreateCall(function, callArguments);

	Value* vtableAddress = this->builder.CreateStructGEP(this->structures[staticType->getClassName()], object, 0, "vtable.address");
	Value* vtable = this->builder.CreateLoad(this->builder.getPtrTy(), vtableAddress, "vtable");
	Value* functionAddress = this->builder.CreateGEP(this->builder.getPtrTy(), vtable, this->builder.getInt64(slot->second), "vtable.method.address");
	Value* functionPointer = this->builder.CreateLoad(this->builder.getPtrTy(), functionAddress, "vtable.method");
	return this->builder.CreateCall(function->getFunctionType(), functionPointer, callArguments);
}


void CodeGenerator::generate() {
	this->collectStructures();
	this->collectVirtualTables();

	for (auto it = this->functions.begin(); it != this->functions.end(); it++) {
		this->currentFunction = it->second;
		this->generateFunction(this->byUniqueName(it->first));
		verifyFunction(*this->currentFunction, &errs());
	}
	this->generateStartFunctions();
	verifyModule(this->module, &errs());
}


void CodeGenerator::generateStartFunctions() {
	if (!this->tree) throw runtime_error("Cannot generate class entry points without a program");

	vector<aast::ClassDeclaration*>* classes = this->tree->getClassDeclarations();
	if (!classes) return;

	Type* i8 = this->builder.getInt8Ty();
	Type* i32 = this->builder.getInt32Ty();
	Type* i64 = this->builder.getInt64Ty();
	Type* ptr = this->builder.getPtrTy();
	FunctionType* startType = FunctionType::get(i32, { i32, ptr }, false);

	// C runtime functions used to decode command-line arguments.
	FunctionCallee atoiFunction = this->module.getOrInsertFunction(
		"atoi", FunctionType::get(i32, { ptr }, false));
	FunctionCallee atofFunction = this->module.getOrInsertFunction(
		"atof", FunctionType::get(this->builder.getDoubleTy(), { ptr }, false));
	FunctionCallee strcmpFunction = this->module.getOrInsertFunction(
		"strcmp", FunctionType::get(i32, { ptr, ptr }, false));
	FunctionCallee strncmpFunction = this->module.getOrInsertFunction(
		"strncmp", FunctionType::get(i32, { ptr, ptr, i64 }, false));
	FunctionCallee strchrFunction = this->module.getOrInsertFunction(
		"strchr", FunctionType::get(ptr, { ptr, i32 }, false));
	FunctionCallee strlenFunction = this->module.getOrInsertFunction(
		"strlen", FunctionType::get(i64, { ptr }, false));

	auto getArgumentText = [&](Value* argv, unsigned int index) -> Value* {
		Value* address = this->builder.CreateGEP(ptr, argv, this->builder.getInt64(index), "argument.address");
		return this->builder.CreateLoad(ptr, address, "argument.text");
	};

	auto hasTypeTag = [&](Value* text, string typeName) -> Value* {
		string prefix = typeName + ":";
		Value* prefixAddress = this->builder.CreateGlobalStringPtr(prefix, "argument.type.prefix");
		Value* comparison = this->builder.CreateCall(
			strncmpFunction, { text, prefixAddress, this->builder.getInt64(prefix.size()) }, "argument.type.compare");
		return this->builder.CreateICmpEQ(comparison, this->builder.getInt32(0), "argument.type.matches");
	};

	auto stripTypeTag = [&](Value* text, string typeName) -> Value* {
		string prefix = typeName + ":";
		Value* tagged = hasTypeTag(text, typeName);
		Value* valueAddress = this->builder.CreateGEP(i8, text, this->builder.getInt64(prefix.size()), "argument.value.address");
		return this->builder.CreateSelect(tagged, valueAddress, text, "argument.value");
	};

	auto createPrimitiveObject = [&](string className, Value* rawValue) -> Value* {
		aast::ClassDeclaration* primitiveClass = this->getClass(className);
		if (!primitiveClass) throw runtime_error("The standard library must declare class " + className);

		Value* object = this->createObject(primitiveClass, {}, {});
		vector<aast::Declaration*> fields = this->getFields(primitiveClass);
		aast::Declaration* valueField = nullptr;
		for (int i = 0; i < fields.size(); i++)
			if (fields.at(i)->getName() == "value") valueField = fields.at(i);
		if (!valueField) throw runtime_error(className + ".value is required for command-line conversion");

		Value* address = this->getFieldAddress(object, primitiveClass, valueField);
		this->builder.CreateStore(this->convertValue(rawValue, this->getFieldType(valueField)), address);
		return object;
	};

	auto createStartArgument = [&](string typeName, Value* text) -> Value* {
		if (typeName == "Integer") {
			Value* rawValue = this->builder.CreateCall(atoiFunction, { text }, "argument.integer");
			return createPrimitiveObject("Integer", rawValue);
		}
		if (typeName == "Float") {
			Value* rawValue = this->builder.CreateCall(atofFunction, { text }, "argument.float");
			return createPrimitiveObject("Float", rawValue);
		}
		if (typeName == "Boolean") {
			Value* isTrue = this->builder.CreateICmpEQ(
				this->builder.CreateCall(strcmpFunction, { text, this->builder.CreateGlobalStringPtr("true") }),
				this->builder.getInt32(0));
			Value* isCapitalTrue = this->builder.CreateICmpEQ(
				this->builder.CreateCall(strcmpFunction, { text, this->builder.CreateGlobalStringPtr("True") }),
				this->builder.getInt32(0));
			Value* isOne = this->builder.CreateICmpEQ(
				this->builder.CreateCall(strcmpFunction, { text, this->builder.CreateGlobalStringPtr("1") }),
				this->builder.getInt32(0));
			Value* rawValue = this->builder.CreateOr(this->builder.CreateOr(isTrue, isCapitalTrue), isOne, "argument.boolean");
			return createPrimitiveObject("Boolean", rawValue);
		}
		if (typeName == "Character") {
			Value* firstCharacter = this->builder.CreateLoad(
				i8, this->builder.CreateGEP(i8, text, this->builder.getInt64(0)), "argument.character");
			return createPrimitiveObject("Character", firstCharacter);
		}
		if (typeName == "ListOfCharacters") {
			aast::ClassDeclaration* listClass = this->getClass("ListOfCharacters");
			if (!listClass) throw runtime_error("The standard library must declare class ListOfCharacters");
			aast::MethodDeclaration* append = this->getMethod(listClass, "append", { "Character" });
			if (!append) throw runtime_error("ListOfCharacters.append(Character) is required for command-line conversion");

			Value* list = this->createObject(listClass, {}, {});
			Value* length = this->builder.CreateCall(strlenFunction, { text }, "argument.string.length");
			IRBuilder<> temporary(this->context);
			temporary.SetInsertPoint(&this->currentFunction->getEntryBlock(), this->currentFunction->getEntryBlock().begin());
			AllocaInst* index = temporary.CreateAlloca(i64, nullptr, "argument.string.index");
			this->builder.CreateStore(this->builder.getInt64(0), index);

			BasicBlock* conditionBlock = BasicBlock::Create(this->context, "argument.string.condition", this->currentFunction);
			BasicBlock* bodyBlock = BasicBlock::Create(this->context, "argument.string.body", this->currentFunction);
			BasicBlock* endBlock = BasicBlock::Create(this->context, "argument.string.end", this->currentFunction);
			this->builder.CreateBr(conditionBlock);

			this->builder.SetInsertPoint(conditionBlock);
			Value* currentIndex = this->builder.CreateLoad(i64, index, "argument.string.current.index");
			Value* hasNext = this->builder.CreateICmpULT(currentIndex, length, "argument.string.has.next");
			this->builder.CreateCondBr(hasNext, bodyBlock, endBlock);

			this->builder.SetInsertPoint(bodyBlock);
			Value* characterAddress = this->builder.CreateGEP(i8, text, currentIndex, "argument.string.character.address");
			Value* rawCharacter = this->builder.CreateLoad(i8, characterAddress, "argument.string.character");
			Value* character = createPrimitiveObject("Character", rawCharacter);
			this->callMethod(list, listClass, append, { character }, true);
			this->builder.CreateStore(this->builder.CreateAdd(currentIndex, this->builder.getInt64(1)), index);
			this->builder.CreateBr(conditionBlock);

			this->builder.SetInsertPoint(endBlock);
			return list;
		}

		// A user-defined class can also be passed as a default-constructed object.
		// Its argument token is the class name (or ClassName:).
		aast::ClassDeclaration* argumentClass = this->getClass(typeName);
		if (argumentClass) return this->createObject(argumentClass, {}, {});

		throw runtime_error("Unsupported command-line parameter type: " + typeName);
	};

	set<string> builtInArgumentTypes = { "Integer", "Float", "Boolean", "Character", "ListOfCharacters" };
	auto canDefaultConstruct = [&](aast::ClassDeclaration* classDeclaration) -> bool {
		if (!classDeclaration) return false;
		bool hasConstructor = false;
		vector<aast::ClassStatement*>* statements = classDeclaration->getClassBody()->getClassStatements();
		for (int i = 0; i < statements->size(); i++) {
			aast::ConstructorDeclaration* constructor = dynamic_cast<aast::ConstructorDeclaration*>(statements->at(i));
			if (!constructor || constructor->getThis() != classDeclaration) continue;
			hasConstructor = true;
			if (constructor->getParameterDeclarations()->empty()) return true;
		}
		return !hasConstructor;
	};
	auto isSupportedArgumentType = [&](string typeName) -> bool {
		if (builtInArgumentTypes.count(typeName)) return true;
		return canDefaultConstruct(this->getClass(typeName));
	};

	for (unsigned int classIndex = 0; classIndex < classes->size(); classIndex++) {
		aast::ClassDeclaration* classDeclaration = classes->at(classIndex);
		if (!classDeclaration) continue;

		string startName = "lang_start_" + to_string(classIndex);
		if (this->module.getFunction(startName))
			throw runtime_error("Duplicate generated entry point: " + startName);

		Function* start = Function::Create(
			startType, Function::ExternalLinkage, startName, this->module);
		start->setCallingConv(CallingConv::C);
		start->getArg(0)->setName("argc");
		start->getArg(1)->setName("argv");

		Value* argc = start->getArg(0);
		Value* argv = start->getArg(1);
		this->currentFunction = start;
		this->currentClass = classDeclaration;
		this->stackSpaces.clear();
		this->thisOverrides.clear();
		BasicBlock* entry = BasicBlock::Create(this->context, "entry", start);
		this->builder.SetInsertPoint(entry);

		struct StartCandidate {
			vector<string> types;
		};

		vector<StartCandidate> candidates;
		vector<aast::ClassStatement*>* statements = classDeclaration->getClassBody()->getClassStatements();
		for (int i = 0; i < statements->size(); i++) {
			aast::ConstructorDeclaration* constructor = dynamic_cast<aast::ConstructorDeclaration*>(statements->at(i));
			if (!constructor || constructor->getThis() != classDeclaration) continue;
			vector<aast::ParameterDeclaration*>* parameters = constructor->getParameterDeclarations();
			vector<string> types = this->getParameterTypes(parameters);
			bool supported = true;
			for (int j = 0; j < types.size(); j++)
				if (!isSupportedArgumentType(types.at(j))) supported = false;
			if (supported) candidates.push_back({ types });
		}

		// A class without explicit constructors has an implicit zero-argument entry.
		if (candidates.empty()) {
			bool hasDeclaredConstructor = false;
			for (int i = 0; i < statements->size(); i++)
				if (dynamic_cast<aast::ConstructorDeclaration*>(statements->at(i))) hasDeclaredConstructor = true;
			if (!hasDeclaredConstructor) candidates.push_back({ {} });
		}

		map<unsigned int, unsigned int> candidatesByArity;
		for (int i = 0; i < candidates.size(); i++)
			candidatesByArity[static_cast<unsigned int>(candidates.at(i).types.size())]++;

		for (int candidateIndex = 0; candidateIndex < candidates.size(); candidateIndex++) {
			StartCandidate& candidate = candidates.at(candidateIndex);
			unsigned int argumentCount = static_cast<unsigned int>(candidate.types.size());
			bool needsTags = candidatesByArity[argumentCount] > 1;

			BasicBlock* argumentCountBlock = BasicBlock::Create(this->context, "start.argument.count.matches", start);
			BasicBlock* nextCandidateBlock = BasicBlock::Create(this->context, "start.next.constructor", start);
			Value* countMatches = this->builder.CreateICmpEQ(argc, this->builder.getInt32(argumentCount), "start.argument.count.matches.value");
			this->builder.CreateCondBr(countMatches, argumentCountBlock, nextCandidateBlock);
			this->builder.SetInsertPoint(argumentCountBlock);

			Value* argumentsMatch = this->builder.getTrue();
			for (unsigned int i = 0; i < argumentCount; i++) {
				Value* text = getArgumentText(argv, i);
				string parameterType = candidate.types.at(i);
				Value* hasExpectedTag = hasTypeTag(text, parameterType);
				bool needsExplicitTag = needsTags || !builtInArgumentTypes.count(parameterType);
				if (needsExplicitTag) {
					Value* validArgument = hasExpectedTag;
					if (!builtInArgumentTypes.count(parameterType)) {
						Value* exactClassName = this->builder.CreateICmpEQ(
							this->builder.CreateCall(strcmpFunction, { text, this->builder.CreateGlobalStringPtr(parameterType) }),
							this->builder.getInt32(0), "start.argument.class.matches");
						validArgument = this->builder.CreateOr(validArgument, exactClassName, "start.argument.class.tag.valid");
					}
					argumentsMatch = this->builder.CreateAnd(argumentsMatch, validArgument, "start.argument.type.matches");
				}
				else if (parameterType != "ListOfCharacters") {
					Value* colon = this->builder.CreateCall(strchrFunction, { text, this->builder.getInt32(':') }, "start.argument.tag.separator");
					Value* hasNoTag = this->builder.CreateICmpEQ(colon, ConstantPointerNull::get(this->builder.getPtrTy()), "start.argument.has.no.tag");
					Value* validTag = this->builder.CreateOr(hasNoTag, hasExpectedTag, "start.argument.tag.valid");
					argumentsMatch = this->builder.CreateAnd(argumentsMatch, validTag, "start.argument.type.matches");
				}
			}

			BasicBlock* constructBlock = BasicBlock::Create(this->context, "start.construct", start);
			this->builder.CreateCondBr(argumentsMatch, constructBlock, nextCandidateBlock);
			this->builder.SetInsertPoint(constructBlock);

			vector<Value*> arguments;
			for (unsigned int i = 0; i < argumentCount; i++) {
				Value* text = getArgumentText(argv, i);
				text = stripTypeTag(text, candidate.types.at(i));
				arguments.push_back(createStartArgument(candidate.types.at(i), text));
			}

			this->createObject(classDeclaration, arguments, candidate.types);
			this->builder.CreateRet(this->builder.getInt32(0));
			this->builder.SetInsertPoint(nextCandidateBlock);
		}

		// No supported constructor matched the argument count and optional type tags.
		this->builder.CreateRet(this->builder.getInt32(1));
		if (verifyFunction(*start, &errs()))
			throw runtime_error("Invalid generated entry point: " + startName);
	}

	this->currentFunction = nullptr;
	this->currentClass = nullptr;
	this->stackSpaces.clear();
	this->thisOverrides.clear();
	this->builder.ClearInsertionPoint();
}


void CodeGenerator::writeIR(string filename) {
	std::error_code error;
	raw_fd_ostream output(filename, error, sys::fs::OF_Text);
	if (error)
		throw runtime_error("Cannot create LLVM IR file: " + error.message());

	this->module.print(output, nullptr);
	output.close();
	if (output.has_error()) {
		output.clear_error();
		throw runtime_error("Error while writing LLVM IR file: " + filename);
	}
}


void CodeGenerator::writeLauncher(string filename) {
	if (!this->tree)
		throw runtime_error("Cannot write launcher without a program");

	vector<aast::ClassDeclaration*>* classes = this->tree->getClassDeclarations();
	if (!classes)
		throw runtime_error("Program has no class declaration collection");

	ofstream output(filename);
	if (!output)
		throw runtime_error("Cannot create launcher source file: " + filename);

	output << "#include <cstring>\n";
	output << "#include <iostream>\n\n";
	output << "using StartFunction = int (*)(int, char**);\n\n";
	output << "struct ClassEntry {\n";
	output << "    const char* name;\n";
	output << "    StartFunction start;\n";
	output << "};\n\n";

	for (unsigned int i = 0; i < classes->size(); i++) {
		if (!classes->at(i))
			throw runtime_error("Program contains a null class declaration");
		output << "extern \"C\" int lang_start_" << i << "(int argc, char** argv);\n";
	}
	output << "\n";

	if (classes->empty()) {
		output << "static const ClassEntry* classes = nullptr;\n";
		output << "static constexpr unsigned int classCount = 0;\n\n";
	}
	else {
		output << "static const ClassEntry classes[] = {\n";
		for (unsigned int i = 0; i < classes->size(); i++) {
			string className = escapeCppString(classes->at(i)->getClassName());
			output << "    { \"" << className << "\", &lang_start_" << i << " },\n";
		}
		output << "};\n";
		output << "static constexpr unsigned int classCount = " << classes->size() << ";\n\n";
	}

	output << R"cpp(
int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: " << argv[0] << " <ClassName> [arguments...]\n";
        return 1;
    }

    for (unsigned int i = 0; i < classCount; i++) {
        if (std::strcmp(argv[1], classes[i].name) == 0) {
            int result = classes[i].start(argc - 2, argv + 2);
            if (result != 0) {
                std::cerr << "Could not construct class " << classes[i].name
                          << " (entry point returned " << result << ")\n";
            }
            return result;
        }
    }

    std::cerr << "Unknown class: " << argv[1] << '\n';
    return 2;
}
)cpp";

	output.flush();
	if (!output)
		throw runtime_error("Error while writing launcher source file: " + filename);
}


void CodeGenerator::generateFunction(aast::ClassStatement* methodOrConstructorDeclaration) {
	if (!methodOrConstructorDeclaration) throw runtime_error("Missing declaration for generated function");
	BasicBlock* entry = BasicBlock::Create(this->context, "entry", this->currentFunction);
	this->builder.SetInsertPoint(entry);
	this->stackSpaces.clear();
	this->currentClass = methodOrConstructorDeclaration->getThis();

	Argument* argument = &*this->currentFunction->arg_begin();
	argument->setName("this");
	this->stackSpaces[this->currentClass] = this->allocateStackSpace(this->currentFunction, argument, "this");
	argument++;

	aast::ConstructorDeclaration* constructor = dynamic_cast<aast::ConstructorDeclaration*>(methodOrConstructorDeclaration);
	aast::MethodDeclaration* method = dynamic_cast<aast::MethodDeclaration*>(methodOrConstructorDeclaration);
	vector<aast::ParameterDeclaration*>* parameters = constructor ? constructor->getParameterDeclarations() : method->getParameterDeclarations();
	for (int i = 0; i < parameters->size(); i++) {
		argument->setName(parameters->at(i)->getName());
		this->stackSpaces[parameters->at(i)] = this->allocateStackSpace(this->currentFunction, argument, parameters->at(i)->getName());
		argument++;
	}

	this->generateAnyBody(constructor ? constructor->getAnyBody() : method->getAnyBody());
	if (!this->builder.GetInsertBlock()->getTerminator()) {
		if (this->currentFunction->getReturnType()->isVoidTy()) this->builder.CreateRetVoid();
		else this->builder.CreateRet(ConstantPointerNull::get(this->builder.getPtrTy()));
	}
}


void CodeGenerator::generateAnyBody(aast::AnyBody* body) {
	if (!body) return;
	for (int i = 0; i < body->getStatements()->size(); i++) {
		if (this->builder.GetInsertBlock()->getTerminator()) break;

		aast::Statement* statement = body->getStatements()->at(i);
		aast::LocalDeclaration* localDeclaration = dynamic_cast<aast::LocalDeclaration*>(statement);
		aast::Assignment* assignment = dynamic_cast<aast::Assignment*>(statement);
		aast::IfStatement* ifStatement = dynamic_cast<aast::IfStatement*>(statement);
		aast::WhileStatement* whileStatement = dynamic_cast<aast::WhileStatement*>(statement);
		aast::ReturnStatement* returnStatement = dynamic_cast<aast::ReturnStatement*>(statement);
		aast::Expression* expression = dynamic_cast<aast::Expression*>(statement);

		if (localDeclaration) this->generateLocalDeclaration(localDeclaration);
		else if (assignment) this->generateAssignment(assignment);
		else if (ifStatement) this->generateIf(ifStatement);
		else if (whileStatement) this->generateWhile(whileStatement);
		else if (returnStatement) this->generateReturn(returnStatement);
		else if (expression) this->generateExpressionStatement(expression);
	}
}


void CodeGenerator::generateLocalDeclaration(aast::LocalDeclaration* localDeclaration) {
	Value* initializer = this->generateExpression(localDeclaration->getExpression());
	if (!initializer || initializer->getType()->isVoidTy())
		throw runtime_error("A local variable cannot be initialized with a void expression");
	this->stackSpaces[localDeclaration] = this->allocateStackSpace(this->currentFunction, initializer, localDeclaration->getName());
}


AllocaInst* CodeGenerator::allocateStackSpace(Function* function, Value* initializer, string name) {
	IRBuilder<> temporary(&function->getEntryBlock(), function->getEntryBlock().begin());
	AllocaInst* space = temporary.CreateAlloca(initializer->getType(), nullptr, name);
	this->builder.CreateStore(initializer, space);
	return space;
}


Value* CodeGenerator::getThisValue(aast::EnclosingEntity* enclosing) {
	if (!this->thisOverrides.empty()) return this->thisOverrides.back().value;
	aast::ClassDeclaration* classDeclaration = enclosing ? enclosing->getThis() : this->currentClass;
	if (!classDeclaration) classDeclaration = this->currentClass;
	auto found = this->stackSpaces.find(classDeclaration);
	if (found == this->stackSpaces.end()) throw runtime_error("Cannot find current this pointer");
	return this->builder.CreateLoad(found->second->getAllocatedType(), found->second, "this.value");
}


aast::ClassDeclaration* CodeGenerator::getThisType(aast::EnclosingEntity* enclosing) {
	if (!this->thisOverrides.empty()) return this->thisOverrides.back().type;
	aast::ClassDeclaration* type = enclosing ? enclosing->getThis() : this->currentClass;
	return type ? type : this->currentClass;
}


Value* CodeGenerator::getFieldAddress(Value* object, aast::ClassDeclaration* classDeclaration, aast::Declaration* declaration) {
	if (!object || !classDeclaration || !declaration) throw runtime_error("Invalid field access");
	int index = this->getFieldIndex(classDeclaration, declaration);
	if (index < 1) throw runtime_error("Cannot find field " + declaration->getName() + " in " + classDeclaration->getClassName());
	return this->builder.CreateStructGEP(this->structures[classDeclaration->getClassName()], object, index, declaration->getName() + ".address");
}


Value* CodeGenerator::loadEntity(aast::Entity* entity, aast::Expression* expression) {
	if (!entity) throw runtime_error("Cannot resolve identifier");
	aast::LocalDeclaration* local = dynamic_cast<aast::LocalDeclaration*>(entity);
	aast::ParameterDeclaration* parameter = dynamic_cast<aast::ParameterDeclaration*>(entity);
	aast::Declaration* declaration = dynamic_cast<aast::Declaration*>(entity);

	if (local || parameter) {
		auto found = this->stackSpaces.find(entity);
		if (found == this->stackSpaces.end()) throw runtime_error("Cannot find stack slot for identifier");
		return this->builder.CreateLoad(found->second->getAllocatedType(), found->second, local ? local->getName() : parameter->getName());
	}

	if (declaration) {
		aast::ClassDeclaration* currentType = this->getThisType(expression->getEnclosing());
		Value* object = this->getThisValue(expression->getEnclosing());
		Value* address = this->getFieldAddress(object, currentType, declaration);
		return this->builder.CreateLoad(this->getFieldType(declaration), address, declaration->getName());
	}

	throw runtime_error("Unsupported identifier declaration");
}


Value* CodeGenerator::convertValue(Value* value, Type* type, bool signedInteger) {
	if (!value || !type || value->getType() == type) return value;
	Type* sourceType = value->getType();
	if (sourceType->isIntegerTy() && type->isIntegerTy())
		return this->builder.CreateIntCast(value, type, signedInteger, "integer.cast");
	if (sourceType->isIntegerTy() && type->isDoubleTy())
		return signedInteger ? this->builder.CreateSIToFP(value, type, "integer.to.float") : this->builder.CreateUIToFP(value, type, "integer.to.float");
	if (sourceType->isDoubleTy() && type->isIntegerTy())
		return this->builder.CreateFPToSI(value, type, "float.to.integer");
	if (sourceType->isPointerTy() && type->isPointerTy()) return value;
	throw runtime_error("Cannot convert generated value to the required LLVM type");
}


Value* CodeGenerator::generateSystemCall(string name, vector<Value*> arguments, bool asAddress) {
	if (startsWith(name, "systemAllocateInteger_")) {
		string value = name.substr(string("systemAllocateInteger_").size());
		return this->builder.getInt32(static_cast<int32_t>(std::stoll(value)));
	}
	if (startsWith(name, "systemAllocateBoolean_")) {
		string value = name.substr(string("systemAllocateBoolean_").size());
		return this->builder.getInt1(std::stoi(value) != 0);
	}
	if (startsWith(name, "systemAllocateCharacter_")) {
		string value = name.substr(string("systemAllocateCharacter_").size());
		return this->builder.getInt8(static_cast<uint8_t>(std::stoul(value)));
	}
	if (startsWith(name, "systemAllocateFloat_")) {
		string value = name.substr(string("systemAllocateFloat_").size());
		size_t separator = value.find('_');
		if (separator == string::npos) throw runtime_error("Invalid floating-point literal system identifier");
		string wholeText = value.substr(0, separator);
		double whole = std::stod(wholeText);
		double fraction = std::stod(value.substr(separator + 1)) / 1000000.0;
		if (!wholeText.empty() && wholeText.at(0) == '-') fraction = -fraction;
		return ConstantFP::get(this->builder.getDoubleTy(), whole + fraction);
	}

	if (name == "systemAllocateInteger") return this->builder.getInt32(0);
	if (name == "systemMinimalInteger") return this->builder.getInt32(std::numeric_limits<int32_t>::min());
	if (name == "systemMaximalInteger") return this->builder.getInt32(std::numeric_limits<int32_t>::max());
	if (name == "systemAllocateBoolean") return this->builder.getInt1(false);
	if (name == "systemAllocateFloat") return ConstantFP::get(this->builder.getDoubleTy(), 0.0);
	if (name == "systemMinimalFloat") return ConstantFP::get(this->builder.getDoubleTy(), std::numeric_limits<double>::lowest());
	if (name == "systemMaximalFloat") return ConstantFP::get(this->builder.getDoubleTy(), std::numeric_limits<double>::max());
	if (name == "systemAllocateCharacter") return this->builder.getInt8(0);
	if (name == "systemAllocateMemory" && arguments.empty()) return ConstantPointerNull::get(this->builder.getPtrTy());

	if (name == "systemFloatToInteger") {
		if (arguments.size() != 1) throw runtime_error("systemFloatToInteger expects one argument");
		Value* value = this->convertValue(arguments.at(0), this->builder.getDoubleTy());
		return this->builder.CreateFPToSI(value, this->builder.getInt32Ty(), "float.to.integer");
	}
	if (name == "systemIntegerToFloat") {
		if (arguments.size() != 1) throw runtime_error("systemIntegerToFloat expects one argument");
		Value* value = this->convertValue(arguments.at(0), this->builder.getInt32Ty());
		return this->builder.CreateSIToFP(value, this->builder.getDoubleTy(), "integer.to.float");
	}
	if (name == "systemIntegerInput") {
		if (!arguments.empty()) throw runtime_error("systemIntegerInput expects no arguments");
		IRBuilder<> temporary(&this->currentFunction->getEntryBlock(), this->currentFunction->getEntryBlock().begin());
		AllocaInst* valueAddress = temporary.CreateAlloca(this->builder.getInt32Ty(), nullptr, "input.integer");
		Value* format = this->builder.CreateGlobalStringPtr("%d", "integer.input.format");
		this->builder.CreateCall(this->scanfFunction, { format, valueAddress });
		return this->builder.CreateLoad(this->builder.getInt32Ty(), valueAddress, "input.integer");
	}

	if (name == "systemIntegerPlus" || name == "systemIntegerMultiply" || name == "systemDivide" || name == "systemModulo") {
		if (arguments.size() != 2) throw runtime_error(name + " expects two arguments");
		Value* left = this->convertValue(arguments.at(0), this->builder.getInt32Ty());
		Value* right = this->convertValue(arguments.at(1), this->builder.getInt32Ty());
		if (name == "systemIntegerPlus") return this->builder.CreateAdd(left, right, "integer.plus");
		if (name == "systemIntegerMultiply") return this->builder.CreateMul(left, right, "integer.multiply");
		if (name == "systemDivide") return this->builder.CreateSDiv(left, right, "integer.divide");
		return this->builder.CreateSRem(left, right, "integer.remainder");
	}

	if (name == "systemFloatPlus" || name == "systemFloatMultiply" || name == "systemFloatDivide") {
		if (arguments.size() != 2) throw runtime_error(name + " expects two arguments");
		Value* left = this->convertValue(arguments.at(0), this->builder.getDoubleTy());
		Value* right = this->convertValue(arguments.at(1), this->builder.getDoubleTy());
		if (name == "systemFloatPlus") return this->builder.CreateFAdd(left, right, "float.plus");
		if (name == "systemFloatMultiply") return this->builder.CreateFMul(left, right, "float.multiply");
		return this->builder.CreateFDiv(left, right, "float.divide");
	}

	if (name == "systemIntegerLess" || name == "systemIntegerLessEqual" || name == "systemIntegerGreater" ||
		name == "systemIntegerGreaterEqual" || name == "systemIntegerEqual") {
		if (arguments.size() != 2) throw runtime_error(name + " expects two arguments");
		Value* left = this->convertValue(arguments.at(0), this->builder.getInt32Ty());
		Value* right = this->convertValue(arguments.at(1), this->builder.getInt32Ty());
		if (name == "systemIntegerLess") return this->builder.CreateICmpSLT(left, right, "integer.less");
		if (name == "systemIntegerLessEqual") return this->builder.CreateICmpSLE(left, right, "integer.less.equal");
		if (name == "systemIntegerGreater") return this->builder.CreateICmpSGT(left, right, "integer.greater");
		if (name == "systemIntegerGreaterEqual") return this->builder.CreateICmpSGE(left, right, "integer.greater.equal");
		return this->builder.CreateICmpEQ(left, right, "integer.equal");
	}

	if (name == "systemFloatLess" || name == "systemFloatLessEqual" || name == "systemFloatGreater" ||
		name == "systemFloatGreaterEqual" || name == "systemFloatEqual") {
		if (arguments.size() != 2) throw runtime_error(name + " expects two arguments");
		Value* left = this->convertValue(arguments.at(0), this->builder.getDoubleTy());
		Value* right = this->convertValue(arguments.at(1), this->builder.getDoubleTy());
		if (name == "systemFloatLess") return this->builder.CreateFCmpOLT(left, right, "float.less");
		if (name == "systemFloatLessEqual") return this->builder.CreateFCmpOLE(left, right, "float.less.equal");
		if (name == "systemFloatGreater") return this->builder.CreateFCmpOGT(left, right, "float.greater");
		if (name == "systemFloatGreaterEqual") return this->builder.CreateFCmpOGE(left, right, "float.greater.equal");
		return this->builder.CreateFCmpOEQ(left, right, "float.equal");
	}

	if (name == "systemNot") {
		if (arguments.size() != 1) throw runtime_error("systemNot expects one argument");
		return this->builder.CreateNot(this->convertValue(arguments.at(0), this->builder.getInt1Ty()), "boolean.not");
	}
	if (name == "systemAnd" || name == "systemOr") {
		if (arguments.size() != 2) throw runtime_error(name + " expects two arguments");
		Value* left = this->convertValue(arguments.at(0), this->builder.getInt1Ty());
		Value* right = this->convertValue(arguments.at(1), this->builder.getInt1Ty());
		return name == "systemAnd" ? this->builder.CreateAnd(left, right, "boolean.and") : this->builder.CreateOr(left, right, "boolean.or");
	}

	if (name == "systemCharacterEqual") {
		if (arguments.size() != 2) throw runtime_error("systemCharacterEqual expects two arguments");
		Value* left = this->convertValue(arguments.at(0), this->builder.getInt8Ty());
		Value* right = this->convertValue(arguments.at(1), this->builder.getInt8Ty());
		return this->builder.CreateICmpEQ(left, right, "character.equal");
	}

	if (name == "systemPrintInteger" || name == "systemPrintLineInteger") {
		if (arguments.size() != 1) throw runtime_error(name + " expects one argument");
		Value* format = this->builder.CreateGlobalStringPtr(name == "systemPrintInteger" ? "%d" : "%d\n", "integer.print.format");
		this->builder.CreateCall(this->printfFunction, { format, this->convertValue(arguments.at(0), this->builder.getInt32Ty()) });
		return nullptr;
	}
	if (name == "systemPrintFloat" || name == "systemPrintLineFloat") {
		if (arguments.size() != 1) throw runtime_error(name + " expects one argument");
		Value* format = this->builder.CreateGlobalStringPtr(name == "systemPrintFloat" ? "%f" : "%f\n", "float.print.format");
		this->builder.CreateCall(this->printfFunction, { format, this->convertValue(arguments.at(0), this->builder.getDoubleTy()) });
		return nullptr;
	}
	if (name == "systemPrintCharacter" || name == "systemPrintLineCharacter") {
		if (arguments.size() != 1) throw runtime_error(name + " expects one argument");
		Value* format = this->builder.CreateGlobalStringPtr(name == "systemPrintCharacter" ? "%c" : "%c\n", "character.print.format");
		Value* character = this->convertValue(arguments.at(0), this->builder.getInt8Ty());
		this->builder.CreateCall(this->printfFunction, { format, this->builder.CreateZExt(character, this->builder.getInt32Ty()) });
		return nullptr;
	}

	if (name == "systemAllocateMemory") {
		if (arguments.size() != 1) throw runtime_error("systemAllocateMemory expects zero or one argument");
		Value* length = this->convertValue(arguments.at(0), this->builder.getInt64Ty());
		Constant* pointerSize = ConstantExpr::getSizeOf(this->builder.getPtrTy());
		Value* size = this->builder.CreateMul(length, pointerSize, "memory.size");
		Value* memory = this->builder.CreateCall(this->mallocFunction, { size }, "memory");
		this->builder.CreateCall(this->memsetFunction, { memory, this->builder.getInt32(0), size });
		return memory;
	}
	if (name == "systemCast") {
		if (arguments.size() != 1) throw runtime_error("systemCast expects one argument");
		return arguments.at(0);
	}
	if (name == "systemShiftMemory") {
		if (arguments.size() != 2) throw runtime_error("systemShiftMemory expects two arguments");
		Value* index = this->convertValue(arguments.at(1), this->builder.getInt64Ty());
		Value* address = this->builder.CreateGEP(this->builder.getPtrTy(), arguments.at(0), index, "memory.shift.address");
		if (asAddress) return address;
		return this->builder.CreateLoad(this->builder.getPtrTy(), address, "memory.shift.value");
	}
	if (name == "systemPrintMemory") {
		if (arguments.size() != 1) throw runtime_error("systemPrintMemory expects one argument");
		this->generateDynamicPrint(arguments.at(0));
		return nullptr;
	}

	throw runtime_error("Unknown system function: " + name);
}


Value* CodeGenerator::generateDynamicPrint(Value* object) {
	aast::ClassDeclaration* classDeclaration = this->getClass("Class");
	if (!classDeclaration) throw runtime_error("The standard library must declare class Class");
	aast::MethodDeclaration* printMethod = this->getMethod(classDeclaration, "print", {});
	if (!printMethod) throw runtime_error("Class.print() is required by systemPrintMemory");
	return this->callMethod(object, classDeclaration, printMethod, {}, true);
}


Value* CodeGenerator::generateLiteral(aast::LiteralBeginningExpression* expression) {
	vector<aast::Statement*>* statements = expression->getLiteralCreationStatements();
	if (!statements || statements->empty()) return nullptr;

	aast::LocalDeclaration* objectDeclaration = dynamic_cast<aast::LocalDeclaration*>(statements->at(0));
	if (!objectDeclaration) throw runtime_error("A literal must begin with its object declaration");
	this->generateLocalDeclaration(objectDeclaration);
	Value* object = this->builder.CreateLoad(this->stackSpaces[objectDeclaration]->getAllocatedType(), this->stackSpaces[objectDeclaration], "literal.object");
	aast::IdentifierBeginningExpression* objectTypeExpression =
		dynamic_cast<aast::IdentifierBeginningExpression*>(objectDeclaration->getExpression());
	aast::ClassDeclaration* type = objectTypeExpression
		? this->getClass(objectTypeExpression->getIdentifier())
		: this->getClass(objectDeclaration->getExpression()->getType());
	if (!type)
		throw runtime_error("Cannot resolve literal object class");
	this->thisOverrides.push_back({ object, type });

	for (int i = 1; i < statements->size(); i++) {
		if (this->builder.GetInsertBlock()->getTerminator()) break;
		aast::Assignment* assignment = dynamic_cast<aast::Assignment*>(statements->at(i));
		aast::LocalDeclaration* local = dynamic_cast<aast::LocalDeclaration*>(statements->at(i));
		aast::Expression* nextExpression = dynamic_cast<aast::Expression*>(statements->at(i));
		if (assignment) this->generateAssignment(assignment);
		else if (local) this->generateLocalDeclaration(local);
		else if (nextExpression) this->generateExpression(nextExpression);
	}

	this->thisOverrides.pop_back();
	return object;
}


Value* CodeGenerator::generateExpressionPrefix(aast::Expression* expression, unsigned int count) {
	if (!expression) return nullptr;
	aast::IdentifierBeginningExpression* identifier = dynamic_cast<aast::IdentifierBeginningExpression*>(expression);
	aast::ThisBeginningExpression* thisExpression = dynamic_cast<aast::ThisBeginningExpression*>(expression);
	aast::BaseBeginningExpression* baseExpression = dynamic_cast<aast::BaseBeginningExpression*>(expression);
	aast::LiteralBeginningExpression* literal = dynamic_cast<aast::LiteralBeginningExpression*>(expression);

	Value* currentValue = nullptr;
	aast::ClassDeclaration* currentType = nullptr;
	unsigned int index = 0;
	bool directCalls = false;

	if (literal) {
		currentValue = this->generateLiteral(literal);
		currentType = this->getClass(expression->getType());
		vector<aast::Statement*>* literalStatements = literal->getLiteralCreationStatements();
		if (!currentType && literalStatements && !literalStatements->empty()) {
			aast::LocalDeclaration* objectDeclaration =
				dynamic_cast<aast::LocalDeclaration*>(literalStatements->at(0));
			aast::IdentifierBeginningExpression* objectTypeExpression = objectDeclaration
				? dynamic_cast<aast::IdentifierBeginningExpression*>(objectDeclaration->getExpression())
				: nullptr;
			if (objectTypeExpression)
				currentType = this->getClass(objectTypeExpression->getIdentifier());
			else if (objectDeclaration && objectDeclaration->getExpression())
				currentType = this->getClass(objectDeclaration->getExpression()->getType());
		}
	}
	else if (identifier) {
		if (startsWith(identifier->getIdentifier(), "system")) {
			if (identifier->getAccessesAndCalls()->empty())
				currentValue = this->generateSystemCall(identifier->getIdentifier(), {});
			else {
				aast::Call* call = dynamic_cast<aast::Call*>(identifier->getAccessesAndCalls()->at(0));
				if (!call) throw runtime_error("A system function must be called");
				vector<aast::Expression*> callExpressions = call->getExpressions();
				vector<Value*> arguments;
				for (int i = 0; i < callExpressions.size(); i++) arguments.push_back(this->generateExpression(callExpressions.at(i)));
				currentValue = this->generateSystemCall(identifier->getIdentifier(), arguments);
			}
			index = 1;
			if (identifier->getIdentifier() == "systemShiftMemory") currentType = this->getClass("Class");
		}
		else {
			aast::Entity* entity = expression->getEnclosing()->searchEverywhere(identifier->getIdentifier(), nullptr);
			aast::ClassDeclaration* classDeclaration = dynamic_cast<aast::ClassDeclaration*>(entity);
			if (classDeclaration) {
				if (identifier->getAccessesAndCalls()->empty())
					throw runtime_error("A class name must be followed by a constructor call");
				aast::Call* call = dynamic_cast<aast::Call*>(identifier->getAccessesAndCalls()->at(0));
				if (!call) throw runtime_error("A class name must be followed by a constructor call");
				vector<aast::Expression*> callExpressions = call->getExpressions();
				vector<Value*> arguments;
				for (int i = 0; i < callExpressions.size(); i++) arguments.push_back(this->generateExpression(callExpressions.at(i)));
				currentValue = this->createObject(classDeclaration, arguments, this->getExpressionTypes(callExpressions));
				currentType = classDeclaration;
				index = 1;
			}
			else {
				currentValue = this->loadEntity(entity, expression);
				if (aast::LocalDeclaration* local = dynamic_cast<aast::LocalDeclaration*>(entity))
					currentType = this->getClass(local->getExpression()->getType());
				else if (aast::ParameterDeclaration* parameter = dynamic_cast<aast::ParameterDeclaration*>(entity))
					currentType = this->getClass(parameter->getType());
				else if (aast::Declaration* declaration = dynamic_cast<aast::Declaration*>(entity))
					currentType = declaration->getExpression()->getType() == "System" ? nullptr : this->getClass(declaration->getExpression()->getType());
			}
		}
	}
	else if (thisExpression) {
		currentValue = this->getThisValue(thisExpression->getEnclosing());
		currentType = this->getThisType(thisExpression->getEnclosing());
	}
	else if (baseExpression) {
		currentValue = this->getThisValue(baseExpression->getEnclosing());
		currentType = this->getBaseClass(this->getThisType(baseExpression->getEnclosing()));
		directCalls = true;
	}

	vector<aast::AccessOrCall*>* accesses = expression->getAccessesAndCalls();
	unsigned int end = std::min<unsigned int>(count, accesses->size());
	for (; index < end; index++) {
		aast::Access* access = dynamic_cast<aast::Access*>(accesses->at(index));
		aast::Call* call = dynamic_cast<aast::Call*>(accesses->at(index));

		if (access) {
			if (index + 1 < end) {
				aast::Call* methodCall = dynamic_cast<aast::Call*>(accesses->at(index + 1));
				if (methodCall) {
					vector<aast::Expression*> callExpressions = methodCall->getExpressions();
					vector<Value*> arguments;
					for (int j = 0; j < callExpressions.size(); j++) arguments.push_back(this->generateExpression(callExpressions.at(j)));
					vector<string> argumentTypes = this->getExpressionTypes(callExpressions);
					aast::MethodDeclaration* method = this->getMethod(currentType, access->getIdentifier(), argumentTypes);
					if (!method) throw runtime_error("Cannot resolve method " + access->getIdentifier());
					currentValue = this->callMethod(currentValue, currentType, method, arguments, !directCalls);
					currentType = method->getType().empty() ? nullptr : this->getClass(method->getType());
					directCalls = false;
					index++;
					continue;
				}
			}

			if (!currentType) throw runtime_error("Cannot access a field on a non-object value");
			vector<aast::Declaration*> fields = this->getFields(currentType);
			aast::Declaration* declaration = nullptr;
			for (int j = 0; j < fields.size(); j++)
				if (fields.at(j)->getName() == access->getIdentifier()) declaration = fields.at(j);
			if (!declaration) throw runtime_error("Cannot find field " + access->getIdentifier() + " in " + currentType->getClassName());
			Value* address = this->getFieldAddress(currentValue, currentType, declaration);
			currentValue = this->builder.CreateLoad(this->getFieldType(declaration), address, declaration->getName());
			currentType = declaration->getExpression()->getType() == "System" ? nullptr : this->getClass(declaration->getExpression()->getType());
			directCalls = false;
		}
		else if (call) {
			vector<aast::Expression*> callExpressions = call->getExpressions();
			vector<Value*> arguments;
			for (int j = 0; j < callExpressions.size(); j++) arguments.push_back(this->generateExpression(callExpressions.at(j)));
			vector<string> argumentTypes = this->getExpressionTypes(callExpressions);
			if (baseExpression || thisExpression) {
				aast::ConstructorDeclaration* constructor = this->getConstructor(currentType, argumentTypes);
				if (constructor) {
					string functionName = this->produceMethodUniqueName(currentType->getClassName(), "this", constructor->getParameterDeclarations());
					vector<Value*> callArguments{ currentValue };
					callArguments.insert(callArguments.end(), arguments.begin(), arguments.end());
					currentValue = this->builder.CreateCall(this->functions.at(functionName), callArguments);
				}
				else if (!argumentTypes.empty()) throw runtime_error("Cannot resolve base constructor");
				currentType = nullptr;
			}
			else if (currentType) {
				aast::ConstructorDeclaration* constructor = this->getConstructor(currentType, argumentTypes);
				if (!constructor) throw runtime_error("Cannot resolve constructor call");
				string functionName = this->produceMethodUniqueName(currentType->getClassName(), "this", constructor->getParameterDeclarations());
				vector<Value*> callArguments{ currentValue };
				callArguments.insert(callArguments.end(), arguments.begin(), arguments.end());
				currentValue = this->builder.CreateCall(this->functions.at(functionName), callArguments);
				currentType = nullptr;
			}
			else throw runtime_error("A call has no class receiver");
		}
	}
	return currentValue;
}


Value* CodeGenerator::generateExpression(aast::Expression* expression) {
	if (!expression) return nullptr;
	return this->generateExpressionPrefix(expression, expression->getAccessesAndCalls()->size() + 1);
}


CodeGenerator::LValue CodeGenerator::generateLValue(aast::Expression* expression) {
	if (!expression) throw runtime_error("Missing assignment target");
	aast::IdentifierBeginningExpression* identifier = dynamic_cast<aast::IdentifierBeginningExpression*>(expression);
	if (identifier && startsWith(identifier->getIdentifier(), "system")) {
		if (identifier->getIdentifier() != "systemShiftMemory" || identifier->getAccessesAndCalls()->empty())
			throw runtime_error("This system expression is not assignable");
		aast::Call* call = dynamic_cast<aast::Call*>(identifier->getAccessesAndCalls()->at(0));
		if (!call) throw runtime_error("systemShiftMemory must be called in an assignment target");
		vector<aast::Expression*> callExpressions = call->getExpressions();
		vector<Value*> arguments;
		for (int i = 0; i < callExpressions.size(); i++) arguments.push_back(this->generateExpression(callExpressions.at(i)));
		return { this->generateSystemCall(identifier->getIdentifier(), arguments, true), this->builder.getPtrTy() };
	}

	if (identifier && identifier->getAccessesAndCalls()->empty()) {
		aast::Entity* entity = expression->getEnclosing()->searchEverywhere(identifier->getIdentifier(), nullptr);
		aast::LocalDeclaration* local = dynamic_cast<aast::LocalDeclaration*>(entity);
		aast::ParameterDeclaration* parameter = dynamic_cast<aast::ParameterDeclaration*>(entity);
		aast::Declaration* declaration = dynamic_cast<aast::Declaration*>(entity);
		if (local || parameter) {
			auto found = this->stackSpaces.find(entity);
			if (found == this->stackSpaces.end()) throw runtime_error("Cannot find assignment target stack slot");
			return { found->second, found->second->getAllocatedType() };
		}
		if (declaration) {
			aast::ClassDeclaration* type = this->getThisType(expression->getEnclosing());
			Value* object = this->getThisValue(expression->getEnclosing());
			return { this->getFieldAddress(object, type, declaration), this->getFieldType(declaration) };
		}
	}

	vector<aast::AccessOrCall*>* accesses = expression->getAccessesAndCalls();
	if (accesses->empty()) throw runtime_error("Assignment target is not a field or variable");
	aast::Access* finalAccess = dynamic_cast<aast::Access*>(accesses->back());
	if (!finalAccess) throw runtime_error("Assignment target must end in a field access");

	Value* object = nullptr;
	aast::ClassDeclaration* currentType = nullptr;
	aast::ThisBeginningExpression* thisExpression = dynamic_cast<aast::ThisBeginningExpression*>(expression);
	aast::BaseBeginningExpression* baseExpression = dynamic_cast<aast::BaseBeginningExpression*>(expression);
	if (thisExpression) {
		object = this->getThisValue(thisExpression->getEnclosing());
		currentType = this->getThisType(thisExpression->getEnclosing());
	}
	else if (baseExpression) {
		object = this->getThisValue(baseExpression->getEnclosing());
		currentType = this->getBaseClass(this->getThisType(baseExpression->getEnclosing()));
	}
	else if (identifier) {
		aast::Entity* entity = expression->getEnclosing()->searchEverywhere(identifier->getIdentifier(), nullptr);
		object = this->loadEntity(entity, expression);
		if (aast::LocalDeclaration* local = dynamic_cast<aast::LocalDeclaration*>(entity)) currentType = this->getClass(local->getExpression()->getType());
		else if (aast::ParameterDeclaration* parameter = dynamic_cast<aast::ParameterDeclaration*>(entity)) currentType = this->getClass(parameter->getType());
		else if (aast::Declaration* declaration = dynamic_cast<aast::Declaration*>(entity)) {
			string type = declaration->getExpression() ? declaration->getExpression()->getType() : "";
			if (type != "System") currentType = this->getClass(type);
		}
	}
	else throw runtime_error("Unsupported assignment target");

	for (unsigned int i = 0; i + 1 < accesses->size(); i++) {
		aast::Access* access = dynamic_cast<aast::Access*>(accesses->at(i));
		aast::Call* call = dynamic_cast<aast::Call*>(accesses->at(i));
		if (access && i + 1 < accesses->size() - 1) {
			aast::Call* methodCall = dynamic_cast<aast::Call*>(accesses->at(i + 1));
			if (methodCall) {
				vector<aast::Expression*> callExpressions = methodCall->getExpressions();
				vector<Value*> arguments;
				for (int j = 0; j < callExpressions.size(); j++) arguments.push_back(this->generateExpression(callExpressions.at(j)));
				aast::MethodDeclaration* method = this->getMethod(currentType, access->getIdentifier(), this->getExpressionTypes(callExpressions));
				if (!method) throw runtime_error("Cannot resolve method in assignment target: " + access->getIdentifier());
				object = this->callMethod(object, currentType, method, arguments, true);
				currentType = method->getType().empty() ? nullptr : this->getClass(method->getType());
				i++;
				continue;
			}
		}
		if (access) {
			if (!currentType) throw runtime_error("Cannot access a field on a non-object assignment target");
			vector<aast::Declaration*> fields = this->getFields(currentType);
			aast::Declaration* declaration = nullptr;
			for (int j = 0; j < fields.size(); j++)
				if (fields.at(j)->getName() == access->getIdentifier()) declaration = fields.at(j);
			if (!declaration) throw runtime_error("Cannot find field in assignment target: " + access->getIdentifier());
			Value* address = this->getFieldAddress(object, currentType, declaration);
			object = this->builder.CreateLoad(this->getFieldType(declaration), address);
			currentType = declaration->getExpression()->getType() == "System" ? nullptr : this->getClass(declaration->getExpression()->getType());
		}
		else if (call) throw runtime_error("Unsupported call in assignment target");
	}

	if (!currentType) throw runtime_error("Assignment target is not an object field");
	vector<aast::Declaration*> fields = this->getFields(currentType);
	aast::Declaration* declaration = nullptr;
	for (int i = 0; i < fields.size(); i++)
		if (fields.at(i)->getName() == finalAccess->getIdentifier()) declaration = fields.at(i);
	if (!declaration) throw runtime_error("Cannot find assignment field " + finalAccess->getIdentifier());
	return { this->getFieldAddress(object, currentType, declaration), this->getFieldType(declaration) };
}

void CodeGenerator::generateAssignment(aast::Assignment* assignment) {
	aast::Expression* targetExpression = assignment->getExpression1();
	vector<aast::AccessOrCall*>* accesses = targetExpression->getAccessesAndCalls();

	// The literal mapper represents array writes as this.set(index) := value.
	// Treat that form as a call with the right-hand side appended as its last argument.
	if (accesses->size() == 2) {
		aast::Access* setter = dynamic_cast<aast::Access*>(accesses->at(0));
		aast::Call* call = dynamic_cast<aast::Call*>(accesses->at(1));
		if (setter && call) {
			Value* receiver = nullptr;
			aast::ClassDeclaration* receiverType = nullptr;
			aast::ThisBeginningExpression* thisExpression = dynamic_cast<aast::ThisBeginningExpression*>(targetExpression);
			aast::BaseBeginningExpression* baseExpression = dynamic_cast<aast::BaseBeginningExpression*>(targetExpression);
			aast::IdentifierBeginningExpression* identifier = dynamic_cast<aast::IdentifierBeginningExpression*>(targetExpression);
			if (thisExpression) {
				receiver = this->getThisValue(thisExpression->getEnclosing());
				receiverType = this->getThisType(thisExpression->getEnclosing());
			}
			else if (baseExpression) {
				receiver = this->getThisValue(baseExpression->getEnclosing());
				receiverType = this->getBaseClass(this->getThisType(baseExpression->getEnclosing()));
			}
			else if (identifier) {
				aast::Entity* entity = targetExpression->getEnclosing()->searchEverywhere(identifier->getIdentifier(), nullptr);
				receiver = this->loadEntity(entity, targetExpression);
				if (aast::LocalDeclaration* local = dynamic_cast<aast::LocalDeclaration*>(entity))
					receiverType = this->getClass(local->getExpression()->getType());
				else if (aast::ParameterDeclaration* parameter = dynamic_cast<aast::ParameterDeclaration*>(entity))
					receiverType = this->getClass(parameter->getType());
				else if (aast::Declaration* declaration = dynamic_cast<aast::Declaration*>(entity)) {
					string type = declaration->getExpression() ? declaration->getExpression()->getType() : "";
					if (type != "System") receiverType = this->getClass(type);
				}
			}

			if (!receiverType && receiver)
				throw runtime_error("Cannot determine receiver class for setter " + setter->getIdentifier());

			if (receiver && receiverType) {
				vector<aast::Expression*> callExpressions = call->getExpressions();
				vector<Value*> arguments;
				for (int i = 0; i < callExpressions.size(); i++)
					arguments.push_back(this->generateExpression(callExpressions.at(i)));

				Value* value = this->generateExpression(assignment->getExpression2());
				if (!value || value->getType()->isVoidTy()) throw runtime_error("Cannot assign a void expression");
				arguments.push_back(value);

				// The setter's final argument comes from the assignment RHS. Resolve its
				// source-level type in the same way as the ordinary call arguments;
				// getType() is often empty for synthetic literals produced by the mapper.
				vector<aast::Expression*> setterExpressions = callExpressions;
				setterExpressions.push_back(assignment->getExpression2());
				vector<string> argumentTypes = this->getExpressionTypes(setterExpressions);

				aast::MethodDeclaration* method = this->getMethod(receiverType, setter->getIdentifier(), argumentTypes);
				if (!method)
					throw runtime_error(
						"Cannot resolve setter method " + setter->getIdentifier() + " on " +
						receiverType->getClassName() + " with arguments " +
						this->signatureKey(setter->getIdentifier(), argumentTypes)
					);
				this->callMethod(receiver, receiverType, method, arguments, !baseExpression);
				return;
			}
		}
	}

	LValue target = this->generateLValue(targetExpression);
	Value* value = this->generateExpression(assignment->getExpression2());
	if (!value || value->getType()->isVoidTy()) throw runtime_error("Cannot assign a void expression");
	value = this->convertValue(value, target.type);
	this->builder.CreateStore(value, target.address);
}


Value* CodeGenerator::generateCondition(aast::Expression* expression) {
	Value* condition = this->generateExpression(expression);
	if (!condition) throw runtime_error("Missing condition expression");
	if (condition->getType()->isIntegerTy(1)) return condition;
	if (!condition->getType()->isPointerTy()) throw runtime_error("Condition must be a Boolean object");

	aast::ClassDeclaration* classDeclaration = this->getClass(expression->getType());
	if (!classDeclaration) classDeclaration = this->getClass("Boolean");
	if (!classDeclaration) throw runtime_error("Cannot resolve Boolean class for condition");
	vector<aast::Declaration*> fields = this->getFields(classDeclaration);
	aast::Declaration* valueField = nullptr;
	for (int i = 0; i < fields.size(); i++) if (fields.at(i)->getName() == "value") valueField = fields.at(i);
	if (!valueField) throw runtime_error("Boolean.value field is required for conditions");
	Value* address = this->getFieldAddress(condition, classDeclaration, valueField);
	return this->builder.CreateLoad(this->builder.getInt1Ty(), address, "condition.value");
}


void CodeGenerator::generateIf(aast::IfStatement* statement) {
	Value* condition = this->generateCondition(statement->getCondition());
	Function* function = this->builder.GetInsertBlock()->getParent();
	BasicBlock* trueBlock = BasicBlock::Create(this->context, "if.true", function);
	BasicBlock* falseBlock = BasicBlock::Create(this->context, "if.false", function);
	BasicBlock* mergeBlock = BasicBlock::Create(this->context, "if.end", function);
	this->builder.CreateCondBr(condition, trueBlock, falseBlock);

	this->builder.SetInsertPoint(trueBlock);
	this->generateAnyBody(statement->getTrueBody());
	if (!this->builder.GetInsertBlock()->getTerminator()) this->builder.CreateBr(mergeBlock);

	this->builder.SetInsertPoint(falseBlock);
	this->generateAnyBody(statement->getFalseBody());
	if (!this->builder.GetInsertBlock()->getTerminator()) this->builder.CreateBr(mergeBlock);

	this->builder.SetInsertPoint(mergeBlock);
}


void CodeGenerator::generateWhile(aast::WhileStatement* statement) {
	Function* function = this->builder.GetInsertBlock()->getParent();
	BasicBlock* conditionBlock = BasicBlock::Create(this->context, "while.condition", function);
	BasicBlock* bodyBlock = BasicBlock::Create(this->context, "while.body", function);
	BasicBlock* endBlock = BasicBlock::Create(this->context, "while.end", function);
	this->builder.CreateBr(conditionBlock);

	this->builder.SetInsertPoint(conditionBlock);
	Value* condition = this->generateCondition(statement->getCondition());
	this->builder.CreateCondBr(condition, bodyBlock, endBlock);

	this->builder.SetInsertPoint(bodyBlock);
	this->generateAnyBody(statement->getBody());
	if (!this->builder.GetInsertBlock()->getTerminator()) this->builder.CreateBr(conditionBlock);

	this->builder.SetInsertPoint(endBlock);
}


void CodeGenerator::generateReturn(aast::ReturnStatement* statement) {
	if (!statement->getExpression()) {
		if (!this->currentFunction->getReturnType()->isVoidTy())
			this->builder.CreateRet(ConstantPointerNull::get(this->builder.getPtrTy()));
		else this->builder.CreateRetVoid();
		return;
	}
	Value* value = this->generateExpression(statement->getExpression());
	if (this->currentFunction->getReturnType()->isVoidTy()) this->builder.CreateRetVoid();
	else this->builder.CreateRet(this->convertValue(value, this->currentFunction->getReturnType()));
}


void CodeGenerator::generateExpressionStatement(aast::Expression* expression) {
	this->generateExpression(expression);
}
