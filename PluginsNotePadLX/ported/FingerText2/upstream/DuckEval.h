// DuckEval is originally developed as part of Fingertext.
// It will be released as a separate project later. 
// Currently there is no license for sharing and reusing.

#ifndef DUCKEVAL_H
#define DUCKEVAL_H

#include <string>
#include <sstream>
#include <stack>
#include <vector>
#include <ctime>        // For the time seed used to generate random number
#include <cmath>        // NPLX: pow, log, sin... (MSVC pulled them in through windows.h)

#include "ConversionUtils.h"   // For the toDouble and toString


#define OPERATOR 0
#define OPERAND 1

int execDuckEval(std::string& output);

class Expression 
{
    public:
        Expression(std::string input);
        int evaluate(std::string& output);
        
    private: 
        std::stack<double> operandStack; 
        std::stack<char> operatorStack;             
        
        std::vector<std::pair<int, std::string>> postfix; // The vaiable for holding  math expression in postfix form
        //std::string errorMessage;
        bool isDecimal;
        bool isError;
    
    private:
        double compute();
        // Implement the following conversion functions if not using together with ConversionUtils
        //std::string toString(const char &);      
        //std::string toString(const double &);     
        //double toDouble(const std::string &); 
        bool isDigit(const char &c);
        int checkOperator(const char&); 
        void parseOperand(const double &);  
        void parseOperator(const char &);
        void processExpression(std::string input);
        std::string rephrasing(std::string input);
        void toPostfix(std::string infix);        
        double operate(const std::string &, const double &, const double &); // calculate result by operator and operand
        void signReplace(std::string& str, const std::string& oldStr, const std::string& newStr,bool negative = false);
        long factorial(long number);
        int isNotEqual(double operand1, double operand2);
        int isEqual(double operand1, double operand2);
        int isSmallerOrEqual(double operand1, double operand2);
        int isGreaterOrEqual(double operand1, double operand2);
        int isSmaller(double operand1, double operand2);
        int isGreater(double operand1, double operand2);
        int operateOr(double operand1, double operand2);
        int operateAnd(double operand1, double operand2);
        long ncr(long operand1, long operand2);
        long npr(long operand1, long operand2);
        long randomNumber(double operand1);
        double randomFraction(double operand1);
        
};


#endif //DUCKEVAL_H