#include <vector>
#include <sstream>
#include <set>
#include <llvm/IR/Type.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Verifier.h>

#include "CodeGenerator.h"
#include "../semantical_analyzer/AASTreeVertices.h"


using namespace llvm;


static vector<aast::ParameterDeclaration*>* expressionsToParameterDeclarations(vector<aast::Expression*>& expressions) {
	vector<aast::ParameterDeclaration*>* parameters = new vector<aast::ParameterDeclaration*>();
	for (int i = 0; i < expressions.size(); i++) {
		aast::ParameterDeclaration* next = new aast::ParameterDeclaration();
		next->setType(expressions.at(i)->getType());
		parameters->push_back(next);
	}
	return parameters;
}


CodeGenerator::CodeGenerator(aast::Program* tree) : builder(context), module("m", context), tree(tree) {
	this->mallocFunction = this->module.getOrInsertFunction(
		"malloc", 
		FunctionType::get(this->builder.getPtrTy(), {this->builder.getInt64Ty()}, false)
	);
}

string CodeGenerator::produceMethodUniqueName(string className, string methodName, vector<aast::ParameterDeclaration*>* parameterDeclarations) {
	if (!parameterDeclarations->size()) return className + "." + methodName;
	string concatenatedParameters;
	for (int i = 0; i < parameterDeclarations->size() - 1; i++)
		concatenatedParameters += parameterDeclarations->at(i)->getName() + ".";
	concatenatedParameters += parameterDeclarations->at(parameterDeclarations->size() - 1)->getName();
	return className + "." + methodName + "." + concatenatedParameters;
}

aast::ClassStatement* CodeGenerator::byUniqueName(string name) {
	istringstream stream(name);
	string next;
	std::getline(stream, next, '.');
	aast::ClassDeclaration* classDeclaration = dynamic_cast<aast::ClassDeclaration*>(this->tree->searchHere(next, nullptr));
	std::getline(stream, next, '.');
	vector<aast::ParameterDeclaration*> parameterDeclarations;
	string type;
	while (std::getline(stream, type, '.')) {
		aast::ParameterDeclaration* parameterDeclaration = new aast::ParameterDeclaration();
		parameterDeclaration->setType(type);
		parameterDeclarations.push_back(parameterDeclaration);
	}
	return dynamic_cast<aast::ClassStatement*>(classDeclaration->getClassBody()->searchEverywhere(next == "this" ? "" : next, &parameterDeclarations));
}

void CodeGenerator::collectStructures() {
	for (int i = 0; i < this->tree->getClassDeclarations()->size(); i++) {
		vector<Type*> classDeclarationTypes;
		std::set<string> collectedDeclarations;
		aast::ClassDeclaration* currentClassDeclaration = this->tree->getClassDeclarations()->at(i);
		do {
			vector<Type*> localClassDeclarationTypes;
			vector<aast::Declaration*> declarations;
			for (int j = 0; j < currentClassDeclaration->getClassBody()->getClassStatements()->size(); j++) {
				aast::Declaration* declaration = dynamic_cast<aast::Declaration*>(currentClassDeclaration->getClassBody()->getClassStatements()->at(j));
				if (!declaration) {
					this->collectFunction(currentClassDeclaration->getClassBody()->getClassStatements()->at(j), this->tree->getClassDeclarations()->at(i)->getClassName());
					continue;
				}
				if (collectedDeclarations.count(declaration->getName())) continue;
				collectedDeclarations.insert(declaration->getName());
				declarations.push_back(declaration);
				if (declaration->getExpression()->getType() != "System") {
					localClassDeclarationTypes.push_back(this->builder.getPtrTy());
					continue;
				}
				aast::IdentifierBeginningExpression* expression = dynamic_cast<aast::IdentifierBeginningExpression*>(declaration->getExpression());
				if (expression->getIdentifier() == "systemAllocateInteger")
					localClassDeclarationTypes.push_back(this->builder.getInt32Ty());
				else if (expression->getIdentifier() == "systemAllocateFloat")
					localClassDeclarationTypes.push_back(this->builder.getDoubleTy());
				else if (expression->getIdentifier() == "systemAllocateBoolean")
					localClassDeclarationTypes.push_back(this->builder.getInt1Ty());
				else if (expression->getIdentifier() == "systemAllocateCharacter")
					localClassDeclarationTypes.push_back(this->builder.getInt8Ty());
				else if (expression->getIdentifier() == "systemAllocateMemory")
					localClassDeclarationTypes.push_back(this->builder.getPtrTy());
			}
			classDeclarationTypes.insert(classDeclarationTypes.begin(), localClassDeclarationTypes.begin(), localClassDeclarationTypes.end());
			currentClassDeclaration = dynamic_cast<aast::ClassDeclaration*>(currentClassDeclaration->searchEverywhere(currentClassDeclaration->getClassBaseName(), nullptr));
			if (currentClassDeclaration)
				for (int i = 0; i < declarations.size(); i++)
					declarations[i]->setIndex(declarations[i]->getIndex() + currentClassDeclaration->getClassBody()->getClassStatements()->size());
		} while (currentClassDeclaration);
		this->structures[this->tree->getClassDeclarations()->at(i)->getClassName()] = StructType::create(this->context, classDeclarationTypes);
	}
}

void CodeGenerator::collectFunction(aast::ClassStatement* classStatement, string inClass) {
	aast::MethodDeclaration* mbMethod = dynamic_cast<aast::MethodDeclaration*>(classStatement);
	aast::ConstructorDeclaration* mbConstructor = dynamic_cast<aast::ConstructorDeclaration*>(classStatement);
	if (mbMethod && this->collectedFunctions.count(produceMethodUniqueName(inClass, mbMethod->getName(), mbMethod->getParameterDeclarations())))
		return;
	else if (mbConstructor && mbConstructor->getThis()->getClassName() != inClass) return;
	vector<Type*> parameterPlaces(
		mbMethod ? mbMethod->getParameterDeclarations()->size() + 1 : mbConstructor->getParameterDeclarations()->size() + 1,
		this->builder.getPtrTy()
	);
	string methodUniqueName = produceMethodUniqueName(inClass, mbMethod ? mbMethod->getName() : "this", mbMethod ? mbMethod->getParameterDeclarations() : mbConstructor->getParameterDeclarations());
	this->functions[methodUniqueName] = Function::Create(
		FunctionType::get(mbConstructor || mbMethod->getType().empty() ? this->builder.getVoidTy() : this->builder.getPtrTy(), parameterPlaces, false),
		Function::ExternalLinkage,
		methodUniqueName,
		this->module
	);
	this->collectedFunctions.insert(methodUniqueName);
}

void CodeGenerator::generate() {
	this->collectStructures();
	for (auto it = this->functions.begin(); it != this->functions.end(); it++) {
		this->currentFunction = it->second;
		this->generateFunction(this->byUniqueName(it->first));
		verifyFunction(*this->currentFunction, &errs());
	}
}

void CodeGenerator::generateFunction(aast::ClassStatement* methodOrConstructorDeclaration) {
	BasicBlock* entry = BasicBlock::Create(this->context, "entry", this->currentFunction);
	this->builder.SetInsertPoint(entry);
	Argument* argument = this->currentFunction->arg_begin();
	argument->setName("this");
	this->stackSpaces[methodOrConstructorDeclaration->getThis()] = this->allocateStackSpace(this->currentFunction, &*argument++, "this");
	aast::ConstructorDeclaration* mbConstructor = dynamic_cast<aast::ConstructorDeclaration*>(methodOrConstructorDeclaration);
	aast::MethodDeclaration* mbMethod = dynamic_cast<aast::MethodDeclaration*>(methodOrConstructorDeclaration);
	vector<aast::ParameterDeclaration*>* parameters = mbConstructor ? mbConstructor->getParameterDeclarations() : mbMethod->getParameterDeclarations();
	for (int i = 0; i < parameters->size(); i++) {
		argument->setName(parameters->at(i)->getName());
		this->stackSpaces[parameters->at(i)] = this->allocateStackSpace(this->currentFunction, &*argument++, parameters->at(i)->getName());
	}
	this->generateAnyBody(mbConstructor ? mbConstructor->getAnyBody() : mbMethod->getAnyBody());
	if (!this->builder.GetInsertBlock()->getTerminator())
		this->builder.CreateRet(ConstantPointerNull::get(this->builder.getPtrTy()));
}

void CodeGenerator::generateAnyBody(aast::AnyBody* body) {
	for (int i = 0; i < body->getStatements()->size(); i++) {
		aast::LocalDeclaration* localDeclaration = dynamic_cast<aast::LocalDeclaration*>(body->getStatements()->at(i));
		aast::Assignment* assignment = dynamic_cast<aast::Assignment*>(body->getStatements()->at(i));
		aast::IfStatement* isStatement = dynamic_cast<aast::IfStatement*>(body->getStatements()->at(i));
		aast::WhileStatement* whileStatement = dynamic_cast<aast::WhileStatement*>(body->getStatements()->at(i));
		aast::ReturnStatement* returnStatement = dynamic_cast<aast::ReturnStatement*>(body->getStatements()->at(i));
		aast::Expression* expression = dynamic_cast<aast::Expression*>(body->getStatements()->at(i));
		if (localDeclaration)
			this->generateLocalDeclaration(localDeclaration);
	}
}

void CodeGenerator::generateLocalDeclaration(aast::LocalDeclaration* localDeclaration) {
	this->stackSpaces[localDeclaration] = this->allocateStackSpace(this->currentFunction, this->generateExpression(localDeclaration->getExpression()), localDeclaration->getName());
}

Value* CodeGenerator::generateExpression(aast::Expression* expression) {
	aast::IdentifierBeginningExpression* idBeginningExpression = dynamic_cast<aast::IdentifierBeginningExpression*>(expression);
	aast::ThisBeginningExpression* thisBeginningExpression = dynamic_cast<aast::ThisBeginningExpression*>(expression);
	aast::BaseBeginningExpression* baseBeginningExpression = dynamic_cast<aast::BaseBeginningExpression*>(expression);
	Value* currentValue = nullptr;
	aast::ClassDeclaration* currentType = nullptr;
	int i = 0;
	if (idBeginningExpression) {
		aast::Entity* entity = expression->getEnclosing()->searchEverywhere(idBeginningExpression->getIdentifier(), nullptr);
		aast::ClassDeclaration* classDeclaration = dynamic_cast<aast::ClassDeclaration*>(entity);
		if (classDeclaration) {  // constructor call
			currentType = classDeclaration;
			aast::Call* call = dynamic_cast<aast::Call*>(idBeginningExpression->getAccessesAndCalls()->at(0));
			i++;
			vector<Value*> arguments;
			for (int i = 0; i < call->getExpressions().size(); i++)
				arguments.push_back(this->generateExpression(call->getExpressions().at(i)));
			ConstantInt* size = this->builder.getInt64(this->module.getDataLayout().getTypeAllocSize(this->structures[classDeclaration->getClassName()]).getFixedValue());
			Value* object = this->builder.CreateCall(this->mallocFunction, { size }, "object");
			currentValue = object;
			arguments.insert(arguments.begin(), object);
			this->builder.CreateCall(
				this->functions[this->produceMethodUniqueName(classDeclaration->getClassName(), "this", expressionsToParameterDeclarations(call->getExpressions()))],
				arguments
			);
		}
		else {  // declaration or parameter
			currentValue = this->builder.CreateLoad(this->builder.getPtrTy(), this->stackSpaces[entity]);
			aast::LocalDeclaration* local = dynamic_cast<aast::LocalDeclaration*>(entity);
			aast::Declaration* declaration = dynamic_cast<aast::Declaration*>(entity);
			aast::ParameterDeclaration* parameter = dynamic_cast<aast::ParameterDeclaration*>(entity);
			if (local)
				currentType = dynamic_cast<aast::ClassDeclaration*>(local->getEnclosing()->searchEverywhere(local->getExpression()->getType(), nullptr));
			if (declaration)
				currentType = dynamic_cast<aast::ClassDeclaration*>(declaration->getEnclosing()->searchEverywhere(declaration->getExpression()->getType(), nullptr));
			if (parameter)
				currentType = dynamic_cast<aast::ClassDeclaration*>(parameter->getEnclosing()->searchEverywhere(parameter->getType(), nullptr));
		}
			
	}
	else if (thisBeginningExpression) {
		currentValue = this->builder.CreateLoad(this->builder.getPtrTy(), this->stackSpaces[thisBeginningExpression->getEnclosing()->getThis()]);
		currentType = thisBeginningExpression->getEnclosing()->getThis();
	}
	else if (baseBeginningExpression) {
		currentValue = this->builder.CreateLoad(this->builder.getPtrTy(), this->stackSpaces[baseBeginningExpression->getEnclosing()->getThis()]);
		currentType = dynamic_cast<aast::ClassDeclaration*>(baseBeginningExpression->getEnclosing()->searchEverywhere(baseBeginningExpression->getEnclosing()->getThis()->getClassBaseName(), nullptr));
	}
	for (; i < expression->getAccessesAndCalls()->size(); i++) {
		aast::Access* access = dynamic_cast<aast::Access*>(expression->getAccessesAndCalls()->at(i));
		aast::Call* call = dynamic_cast<aast::Call*>(expression->getAccessesAndCalls()->at(i));
		aast::Call* furtherCall = dynamic_cast<aast::Call*>(expression->getAccessesAndCalls()->at(i < expression->getAccessesAndCalls()->size() - 1 ? i + 1 : i));
		if (access && furtherCall) {
			i++;
			aast::MethodDeclaration* method = dynamic_cast<aast::MethodDeclaration*>(currentType->getClassBody()->searchHere(access->getIdentifier(), expressionsToParameterDeclarations(furtherCall->getExpressions())));
			vector<Value*> arguments{ currentValue };
			for (int j = 0; j < furtherCall->getExpressions().size(); j++)
				arguments.push_back(this->generateExpression(furtherCall->getExpressions().at(j)));
			currentValue = this->builder.CreateCall(
				this->functions[this->produceMethodUniqueName(method->getThis()->getClassName(), access->getIdentifier(), expressionsToParameterDeclarations(furtherCall->getExpressions()))],
				arguments
			);
			currentType = dynamic_cast<aast::ClassDeclaration*>(expression->getEnclosing()->searchEverywhere(method->getType(), nullptr));
		}
		else if (call) {
			aast::MethodDeclaration* method = dynamic_cast<aast::MethodDeclaration*>(currentType->getClassBody()->searchHere("", expressionsToParameterDeclarations(call->getExpressions())));
			vector<Value*> arguments{ currentValue };
			for (int j = 0; j < call->getExpressions().size(); j++)
				arguments.push_back(this->generateExpression(call->getExpressions().at(j)));
			currentValue = this->builder.CreateCall(
				this->functions[this->produceMethodUniqueName(method->getThis()->getClassName(), "this", expressionsToParameterDeclarations(call->getExpressions()))],
				arguments
			);
		}
		else if (access) {
			aast::Declaration* declaration = dynamic_cast<aast::Declaration*>(currentType->getClassBody()->searchHere(access->getIdentifier(), nullptr));
			auto* address = this->builder.CreateStructGEP(this->structures[currentType->getClassName()], currentValue, declaration->getIndex());
			currentValue = this->builder.CreateLoad(this->builder.getPtrTy(), address);
			currentType = dynamic_cast<aast::ClassDeclaration*>(declaration->searchEverywhere(declaration->getExpression()->getType(), nullptr));
		}
	}
	return currentValue;
}

void CodeGenerator::generateAssignment(aast::Assignment* assignment) {
	
}

AllocaInst* CodeGenerator::allocateStackSpace(Function* f, Value* initializer, string name) {
	IRBuilder<> temp(&f->getEntryBlock(), f->getEntryBlock().begin());
	AllocaInst* space = temp.CreateAlloca(this->builder.getPtrTy(), nullptr, name);
	this->builder.CreateStore(initializer, space);
	return space;
}

