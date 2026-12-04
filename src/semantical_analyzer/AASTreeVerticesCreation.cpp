#include "AASTreeVertices.h"


void aast::Entity::setMultiSpan(MultiSpan multiSpan) {
	this->multiSpan = new MultiSpan(multiSpan.begin, multiSpan.end);
}
MultiSpan aast::Entity::getMultiSpan() {
	return *this->multiSpan;
}


void aast::Program::addClassDeclaration(aast::ClassDeclaration* classDeclaration) {
	this->classDeclarations.push_back(classDeclaration);
}
vector<aast::ClassDeclaration*>* aast::Program::getClassDeclarations() {
	return &this->classDeclarations;
}


void aast::ClassDeclaration::setClassName(string name) {
	this->name = name;
}
string aast::ClassDeclaration::getClassName() {
	return this->name;
}
void aast::ClassDeclaration::setClassBaseName(string baseName) {
	this->baseName = baseName;
}
string aast::ClassDeclaration::getClassBaseName() {
	return this->baseName;
}
void aast::ClassDeclaration::setClassBody(aast::ClassBody* classBody) {
	this->classBody = classBody;
}
aast::ClassBody* aast::ClassDeclaration::getClassBody() {
	return this->classBody;
}


void aast::ClassBody::addClassStatement(aast::ClassStatement* classStatement) {
	this->classStatements.push_back(classStatement);
}
vector<aast::ClassStatement*>* aast::ClassBody::getClassStatements() {
	return &this->classStatements;
}


void aast::MethodDeclaration::setName(string name) {
	this->name = name;
}
string aast::MethodDeclaration::getName() {
	return this->name;
}
void aast::MethodDeclaration::setType(string type) {
	this->type = type;
}
string aast::MethodDeclaration::getType() {
	return this->type;
}
void aast::MethodDeclaration::setAnyBody(aast::AnyBody* body) {
	this->body = body;
}
aast::AnyBody* aast::MethodDeclaration::getAnyBody() {
	return this->body;
}
void aast::MethodDeclaration::addParameterDeclaration(aast::ParameterDeclaration* parameterDeclaration) {
	this->parameterDeclarations.push_back(parameterDeclaration);
}
vector<aast::ParameterDeclaration*>* aast::MethodDeclaration::getParameterDeclarations() {
	return &this->parameterDeclarations;
}


void aast::ParameterDeclaration::setName(string name) {
	this->name = name;
}
string aast::ParameterDeclaration::getName() {
	return this->name;
}
void aast::ParameterDeclaration::setType(string type) {
	this->type = type;
}
string aast::ParameterDeclaration::getType() {
	return this->type;
}


void aast::AnyBody::addStatement(aast::Statement* statement) {
	this->statements.push_back(statement);
}
vector<aast::Statement*>* aast::AnyBody::getStatements() {
	return &this->statements;
}


void aast::LocalDeclaration::setName(string name) {
	this->name = name;
}
string aast::LocalDeclaration::getName() {
	return this->name;
}
void aast::LocalDeclaration::setExpression(aast::Expression* expression) {
	this->expression = expression;
}
aast::Expression* aast::LocalDeclaration::getExpression() {
	return this->expression;
}
void aast::LocalDeclaration::setIndex(int index) {
	this->index = index;
}
const int aast::LocalDeclaration::getIndex() {
	return this->index;
}


void aast::Expression::addAccessOrCall(aast::AccessOrCall* accessOrCall) {
	this->accessesAndCalls.push_back(accessOrCall);
}
vector<aast::AccessOrCall*>* aast::Expression::getAccessesAndCalls() {
	return &this->accessesAndCalls;
}
string aast::Expression::getType() {
	return this->type;
}


void aast::IdentifierBeginningExpression::setIdentifier(string identifier) {
	this->identifier = identifier;
}
string aast::IdentifierBeginningExpression::getIdentifier() {
	return this->identifier;
}


void aast::LiteralBeginningExpression::addLiteralCreationStatement(aast::Statement* statement) {
	this->literalCreationStatements.push_back(statement);
}
vector<aast::Statement*>* aast::LiteralBeginningExpression::getLiteralCreationStatements() {
	return &this->literalCreationStatements;
}


void aast::Access::setIdentifier(string identifier) {
	this->identifier = identifier;
}
string aast::Access::getIdentifier() {
	return this->identifier;
}


void aast::Call::addExpression(aast::Expression* expression) {
	this->expressions.push_back(expression);
}
vector<aast::Expression*> aast::Call::getExpressions() {
	return this->expressions;
}


void aast::Assignment::setExpression1(aast::Expression* expression1) {
	this->expression1 = expression1;
}
aast::Expression* aast::Assignment::getExpression1() {
	return this->expression1;
}
void aast::Assignment::setExpression2(aast::Expression* expression2) {
	this->expression2 = expression2;
}
aast::Expression* aast::Assignment::getExpression2() {
	return this->expression2;
}


void aast::IfStatement::setCondition(aast::Expression* condition) {
	this->condition = condition;
}
aast::Expression* aast::IfStatement::getCondition() {
	return this->condition;
}
void aast::IfStatement::addTrueStatement(aast::Statement* statement) {
	this->trueBody->addStatement(statement);
}
aast::AnyBody* aast::IfStatement::getTrueBody() {
	return this->trueBody;
}
void aast::IfStatement::addFalseStatement(aast::Statement* statement) {
	this->falseBody->addStatement(statement);
}
aast::AnyBody* aast::IfStatement::getFalseBody() {
	return this->falseBody;
}


void aast::WhileStatement::setCondition(aast::Expression* condition) {
	this->condition = condition;
}
aast::Expression* aast::WhileStatement::getCondition() {
	return this->condition;
}
void aast::WhileStatement::addStatement(aast::Statement* statement) {
	this->body->addStatement(statement);
}
aast::AnyBody* aast::WhileStatement::getBody() {
	return this->body;
}


void aast::ReturnStatement::setExpression(aast::Expression* expression) {
	this->expression = expression;
}
aast::Expression* aast::ReturnStatement::getExpression() {
	return this->expression;
}


void aast::ConstructorDeclaration::setAnyBody(aast::AnyBody* body) {
	this->body = body;
}
aast::AnyBody* aast::ConstructorDeclaration::getAnyBody() {
	return this->body;
}
void aast::ConstructorDeclaration::addParameterDeclaration(aast::ParameterDeclaration* parameterDeclaration) {
	this->parameterDeclarations.push_back(parameterDeclaration);
}
vector<aast::ParameterDeclaration*>* aast::ConstructorDeclaration::getParameterDeclarations() {
	return &this->parameterDeclarations;
}


void aast::Declaration::setName(string name) {
	this->name = name;
}
string aast::Declaration::getName() {
	return this->name;
}
void aast::Declaration::setExpression(aast::Expression* expression) {
	this->expression = expression;
}
aast::Expression* aast::Declaration::getExpression() {
	return this->expression;
}
void aast::Declaration::setIndex(int index) {
	this->index = index;
}
const int aast::Declaration::getIndex() {
	return this->index;
}
