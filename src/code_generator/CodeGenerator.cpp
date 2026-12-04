#include <vector>
#include <sstream>
#include <set>
#include <llvm/IR/Type.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/BasicBlock.h>

#include "CodeGenerator.h"
#include "../semantical_analyzer/AASTreeVertices.h"


using namespace llvm;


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
	for (auto it = this->functions.begin(); it != this->functions.end(); it++)
		this->generateFunction(it->second, this->byUniqueName(it->first));
}

void CodeGenerator::generateFunction(Function* f, aast::ClassStatement* methodOrConstructorDeclaration) {
	BasicBlock* entry = BasicBlock::Create(this->context, "entry", f);
	this->builder.SetInsertPoint(entry);
}

